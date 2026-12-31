// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The games Headstart has on. Each one's backend listens on a local port of its own, written
//! into the game's settings file before the load together with the tracker smoothing.

use std::net::UdpSocket;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};

use headstart_core::locale::Msg;
use headstart_core::package::order::{self, Order};
use headstart_core::package::store::Installed;
use headstart_core::prefs::game::{self, BackendSmoothing};
use headstart_core::{game_files, inject, msg, process, Error};
use parking_lot::Mutex;
use tauri::{AppHandle, Manager};

use crate::games::identity_of;
use crate::packages::{self, Ready};
use crate::tracker::PLAYERS;
use crate::{online, plugin_games, smoothing, App};

/// A game Headstart has on: the local port its backend listens on, its settings file, and the
/// tracker smoothing last written into that file.
pub struct Relay {
    pub port: u16,
    pub file: PathBuf,
    pub smoothing: Option<BackendSmoothing>,
    /// `EngineInfo::vr_full_size`.
    pub vr_full_size: bool,
    /// `Profiled::Named`'s.
    pub seated: bool,
}

/// Held from writing a game's UdpPort to the end of the load: two copies of one game share
/// one options file, so a second load must not change the port before the first backend has
/// read it. Also held while the tracker smoothing is written into the games' files.
pub(crate) static ENABLING: Mutex<()> = Mutex::new(());
/// Set while an update is going in, when nothing is loaded into a game. Set and read holding ENABLING.
static UPDATING: AtomicBool = AtomicBool::new(false);

/// Keeps every game from being loaded into until it is dropped.
pub struct LoadsHeldOff;

/// Holds off loading, once a load already running is done.
pub fn hold_off_loads() -> LoadsHeldOff {
    let _held = ENABLING.lock();
    UPDATING.store(true, Ordering::Relaxed);
    LoadsHeldOff
}

/// Whether an update is going in. Asked holding ENABLING.
pub fn updating() -> bool {
    UPDATING.load(Ordering::Relaxed)
}

impl Drop for LoadsHeldOff {
    fn drop(&mut self) {
        UPDATING.store(false, Ordering::Relaxed);
    }
}

/// Set when the tracker smoothing the games should have may have changed since it was last
/// written. Whoever holds ENABLING writes until it is clear (`App::write_smoothing`).
static SMOOTHING_DIRTY: AtomicBool = AtomicBool::new(false);

impl App {
    /// The tracker smoothing the games' backends should run now.
    pub fn backend_smoothing(&self) -> Result<BackendSmoothing, String> {
        let own = self.own_players();
        self.settings_with(|f| smoothing::for_backends(f, own))
    }

    /// HeadStart is done with this game while it still runs: nothing more is passed on to it, and
    /// it leaves the headset at the next look. Whether the tracker was passed on to it until now.
    pub fn stop_game(&self, pid: u32) -> bool {
        let mut relays = self.relays.lock();
        self.headset.lock().let_go(pid);
        relays.remove(&pid).is_some()
    }

    /// The players whose poses HeadStart sends itself: the running webcam's and the headset's.
    fn own_players(&self) -> [Option<u8>; 2] {
        let tracker_port = self.tracker.lock().port;
        let webcam = self.webcam.lock().as_ref().filter(|r| r.running()).and_then(|r| r.player(tracker_port));
        [webcam, self.headset.lock().tracking().then_some(1)]
    }

    /// What `backend_smoothing` says of one player, without the list: whether the backends
    /// smooth that player's tracker, and the amount as they are told it. HeadStart's own trackers
    /// are asked only about a player the settings list.
    pub fn player_smoothing(&self, player: u8) -> Result<(bool, f64), String> {
        let (listed, amount) = self.settings_with(|f| f.tracker_smoothing_for(player))?;
        let amount = f64::from(amount as f32);
        if !listed {
            return Ok((false, amount));
        }
        Ok((!self.own_players().contains(&Some(player)), amount))
    }

    /// Writes the tracker smoothing into every game Headstart has on whose file does not hold it
    /// yet. The backend reloads its file when it changes. Never waits for ENABLING, which a
    /// game's load holds for as long as the injection takes: while another thread holds it,
    /// that thread writes this change before it lets go (a load reconciles after).
    pub fn write_smoothing(&self) {
        SMOOTHING_DIRTY.store(true, Ordering::Release);
        loop {
            let Some(held) = ENABLING.try_lock() else { return };
            while SMOOTHING_DIRTY.swap(false, Ordering::AcqRel) {
                self.write_smoothing_held();
            }
            drop(held);
            // A change that came in after the last pass but before ENABLING was let go.
            if !SMOOTHING_DIRTY.load(Ordering::Acquire) {
                return;
            }
        }
    }

    fn write_smoothing_held(&self) {
        let want = match self.backend_smoothing() {
            Ok(want) => want,
            Err(e) => {
                *self.smoothing_error.lock() = Some(msg!("error.smoothing_read").because(e));
                return;
            }
        };
        let pending: Vec<(u32, PathBuf)> = self
            .relays
            .lock()
            .iter()
            .filter(|(_, r)| r.smoothing.as_ref() != Some(&want))
            .map(|(pid, r)| (*pid, r.file.clone()))
            .collect();
        let mut failed = Vec::new();
        for (pid, file) in pending {
            match game::set_headstart_rows(&file, None, &want) {
                Ok(()) => {
                    if let Some(r) = self.relays.lock().get_mut(&pid) {
                        r.smoothing = Some(want.clone());
                    }
                }
                Err(e) => failed.push(e.to_string()),
            }
        }
        *self.smoothing_error.lock() = (!failed.is_empty()).then(|| msg!("error.smoothing_write").because(failed.join("; ")));
    }
}

/// Where a game's player ports are found: below 49152, where Windows' dynamic port range starts
/// by default. A backend opens player n's port only when it starts, or at that player's first
/// frame, and until then a socket bound to port 0 in any program, Headstart's own relay sockets
/// included, may be given it. Windows lets the backend bind 0.0.0.0 on a port such a socket holds on
/// 127.0.0.1, and passes the datagrams sent to 127.0.0.1 to that socket, so the player's tracker
/// never reaches the game (Horizon Chase Turbo, 2026-12-03: player one's relay socket held player
/// two's port).
/// The last of them are the plugin games' own (`plugin_games::port`).
#[cfg(windows)]
const GAME_PORTS: std::ops::Range<u16> = 40000..49136;
/// On Linux below 32768, where its dynamic range (net.ipv4.ip_local_port_range) starts by
/// default and runs to 60999, over the whole of Windows' stretch. A game under Wine is given its
/// port-0 sockets from the host's range. The plugin games' own are just below.
#[cfg(not(windows))]
const GAME_PORTS: std::ops::Range<u16> = 23000..32768;

/// Holds UDP port `p` on both addresses while the caller looks at the next. Windows lets a port
/// another socket holds on 127.0.0.1 alone still bind on 0.0.0.0, so it is tried on each.
#[cfg(windows)]
fn port_free(p: u16) -> Option<(UdpSocket, UdpSocket)> {
    Some((UdpSocket::bind(("127.0.0.1", p)).ok()?, UdpSocket::bind(("0.0.0.0", p)).ok()?))
}

/// Holds UDP port `p` while the caller looks at the next. Linux refuses 0.0.0.0 for a port any
/// address holds, and the loopback bind after it as well, so the one bind answers for both.
#[cfg(not(windows))]
fn port_free(p: u16) -> Option<UdpSocket> {
    UdpSocket::bind(("0.0.0.0", p)).ok()
}

/// The first of `PLAYERS` free local UDP ports in a row in `range`, one for each player's relay,
/// clear of the blocks starting at `taken` (the games Headstart has on). A port is free when it
/// binds on both 127.0.0.1 and 0.0.0.0, as either alone binds beside a socket on the other.
fn free_udp_ports_in(range: std::ops::Range<u16>, taken: &[u16]) -> Result<u16, String> {
    let step = PLAYERS as u16;
    let mut first = range.start;
    while first + step <= range.end {
        let clear = taken.iter().all(|&t| t.saturating_add(step) <= first || first + step <= t);
        if clear {
            let held: Vec<_> = (first..first + step).map_while(port_free).collect();
            if held.len() == PLAYERS {
                return Ok(first);
            }
        }
        first += step;
    }
    Err(format!("no {PLAYERS} free UDP ports in a row from {} to {}", range.start, range.end - 1))
}

/// What came of a load.
pub enum Load {
    /// The backend is in, listening on this port.
    On(u16),
    /// Nothing was loaded yet: the game's package is still downloading, the player has the
    /// online warning to answer, or Headstart is being updated. Why, to show.
    Waiting(Msg),
}

/// Tells the backend a port of its own, loads it into the game and starts passing the
/// tracker on to it. A game whose profile warns about online play is loaded into only once the
/// player clicks OK on the warning (`online::consent`), and is refused once they click Cancel.
/// A game Headstart's catalog has a package for loads it, in the version Play would start it
/// with, once that is downloaded (`packages::ready_for`). `by_hand` (try untested, accepted
/// warning) turns it on when the player clicks OK or the download is in or has failed.
/// Blocks for as long as the load takes, never for the warning. Nothing is loaded into a game
/// that loads the backend itself (`plugin_games`).
pub fn load_backend(app: &AppHandle, dll: &Path, pid: u32, by_hand: Option<(bool, bool)>) -> Result<Load, Msg> {
    if let Some(joined) = plugin_games::join(app, dll, pid)? {
        return Ok(joined);
    }
    if let online::Consent::Waiting(why) = online::consent(app, pid, dll, by_hand)? {
        return Ok(Load::Waiting(why));
    }
    let installed = match packages::ready_for(app, pid, by_hand)? {
        Ready::Downloading(why) => return Ok(Load::Waiting(why)),
        Ready::Package(installed) => Some(installed),
        Ready::NoPackage => None,
    };
    let state = app.state::<App>();
    // A backend that can't open its log would leave the game showing as loading.
    let place = game_files::Place::for_dll(dll, game_files::Known::for_game(pid).map_err(|e| e.to_string())?).map_err(|e| e.to_string())?;
    game_files::make_folders(&place).map_err(|e| e.to_string())?;
    let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
    let file = game_files::take_old_settings(&place, dll, &exe).map_err(|e| e.to_string())?;
    let info = identity_of(app, pid)?.info;
    let (vr_full_size, seated) = (info.vr_full_size, info.profile.as_ref().is_some_and(headstart_core::profiled::Profiled::seated));
    let loaded = {
        let _held = ENABLING.lock();
        if UPDATING.load(Ordering::Relaxed) {
            return Ok(Load::Waiting(msg!("enable.updating")));
        }
        let loaded = load_held(&state, dll, pid, &file, &place, &exe, installed.as_ref());
        // Listed before ENABLING is let go: the next load picks its ports clear of this game's,
        // whose players past the first may not have bound theirs yet.
        if let Ok((port, smoothing)) = &loaded {
            state.relays.lock().insert(pid, Relay { port: *port, file, smoothing: Some(smoothing.clone()), vr_full_size, seated });
        }
        loaded
    };
    // A smoothing change made during the load is written now, whether or not it loaded.
    let port = match loaded {
        Ok((port, _)) => port,
        Err(e) => {
            state.write_smoothing();
            return Err(e);
        }
    };
    state.reconcile();
    Ok(Load::On(port))
}

/// The part of a load that runs holding ENABLING. `installed` is the package the backend is
/// to load, given the port the load picks in its order.
fn load_held(
    state: &App,
    dll: &Path,
    pid: u32,
    file: &Path,
    place: &game_files::Place,
    exe: &Path,
    installed: Option<&Installed>,
) -> Result<(u16, BackendSmoothing), Msg> {
    // A second load of the same game (two picks, or a pick beside Auto head tracking) waits here and
    // must not change the port the first one's backend reads.
    // Any backend: the one in the game may be from a set another has taken the place of.
    if process::backend_module(pid).map_err(not_let_in)?.is_some() {
        return Err(msg!("enable.already_on"));
    }
    let smoothing = state.backend_smoothing()?;
    let taken: Vec<u16> = state.relays.lock().values().map(|r| r.port).collect();
    let port = free_udp_ports_in(GAME_PORTS, &taken)?;
    game::set_headstart_rows(file, Some(port), &smoothing).map_err(|e| e.to_string())?;
    let order = match installed {
        Some(installed) => {
            let started = process::started(pid).map_err(|e| e.to_string())?;
            Some(Order::for_package(place, exe, started, installed, port).map_err(|e| e.to_string())?)
        }
        None => None,
    };
    // Written with no package too: an order an earlier process with this id left would be read as this one's.
    order::prepare(place, pid, order.as_ref()).map_err(|e| e.to_string())?;
    if let Err(e) = inject::inject(pid, dll) {
        // A load that timed out may still finish, and the backend it starts reads the order.
        if matches!(e, headstart_core::Error::LoadTimedOut { .. }) {
            return Err(e.into());
        }
        // Left behind, the order would wait for a backend that never came.
        if let Err(gone) = order::prepare(place, pid, None) {
            return Err(format!("{e}; and its order was not deleted: {gone}").into());
        }
        return Err(not_let_in(e));
    }
    Ok((port, smoothing))
}

/// Why Headstart could not load into a game: Windows may not let it, as when the game runs as
/// administrator and Headstart does not.
fn not_let_in(e: Error) -> Msg {
    if e.access_denied() {
        return msg!("enable.needs_admin").because(e);
    }
    e.into()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::settings::{Edit, Setting};
    use crate::testing::auto_app;
    use parking_lot::Mutex;

    /// The game port tests take turns, and each process starts its own stretch of GAME_PORTS, so
    /// that no two runs pick one block before either binds it.
    static PICKING: Mutex<()> = Mutex::new(());

    fn ports(taken: &[u16]) -> u16 {
        let start = GAME_PORTS.start + (std::process::id() % 100) as u16 * 64;
        free_udp_ports_in(start..GAME_PORTS.end, taken).unwrap()
    }

    /// Player n's tracker, sent to Headstart's port + n - 1, reaches the game's port + n - 1 when
    /// other sockets were bound to port 0 between the pick and the backend opening its ports, as
    /// Headstart's own relay sockets were in Horizon Chase Turbo (2026-12-03). The ports come
    /// from a stretch of GAME_PORTS of this process's own.
    #[test]
    fn each_player_s_tracker_reaches_that_player_s_port_in_the_game() {
        use headstart_core::opentrack::Receiver;
        use std::time::Duration;
        let _turn = PICKING.lock();
        let game = ports(&[]);
        let tracker = ports(&[game]);
        assert!(tracker >= game + PLAYERS as u16 || tracker + PLAYERS as u16 <= game, "{tracker} overlaps {game}");
        let others: Vec<UdpSocket> = (0..2 * PLAYERS).map(|_| UdpSocket::bind(("127.0.0.1", 0)).unwrap()).collect();
        let receivers: Vec<Receiver> =
            (0..PLAYERS as u16).map(|n| Receiver::start(tracker + n, vec![game + n]).unwrap()).collect();
        let backend: Vec<UdpSocket> = (0..PLAYERS as u16)
            .map(|n| {
                let s = UdpSocket::bind(("0.0.0.0", game + n)).unwrap();
                s.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
                s
            })
            .collect();
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let mut buf = [0u8; 64];
        for n in 0..PLAYERS as u16 {
            let mut pose = [0u8; 48];
            pose[..8].copy_from_slice(&f64::from(n + 1).to_le_bytes());
            sender.send_to(&pose, ("127.0.0.1", tracker + n)).unwrap();
            let (len, from) = backend[n as usize]
                .recv_from(&mut buf)
                .unwrap_or_else(|e| panic!("player {}'s port {} heard nothing: {e}", n + 1, game + n));
            assert_eq!(&buf[..len], &pose[..], "player {}", n + 1);
            assert!(
                !(game..game + PLAYERS as u16).contains(&from.port()),
                "player {}'s datagram came from {from}, one of the game's player ports",
                n + 1
            );
        }
        drop((others, receivers));
    }

    /// What keeps a player's port from being taken before the backend binds it: Windows hands
    /// out no port in GAME_PORTS to a socket bound to port 0, on either address.
    #[test]
    fn no_socket_bound_to_port_0_is_given_a_game_port() {
        let held: Vec<UdpSocket> = (0..300)
            .flat_map(|_| [UdpSocket::bind(("127.0.0.1", 0)).unwrap(), UdpSocket::bind(("0.0.0.0", 0)).unwrap()])
            .collect();
        for s in &held {
            let port = s.local_addr().unwrap().port();
            assert!(!GAME_PORTS.contains(&port), "a socket bound to port 0 was given {port}, inside GAME_PORTS");
        }
    }

    #[test]
    fn the_game_ports_skip_a_game_already_on_and_a_port_held_on_either_address() {
        let _turn = PICKING.lock();
        let first = ports(&[]);
        let next = ports(&[first]);
        assert!(next >= first + PLAYERS as u16, "{next} overlaps the game on {first}");
        let on_loopback = UdpSocket::bind(("127.0.0.1", next + 3)).unwrap();
        let after_loopback = ports(&[first]);
        assert!(after_loopback > next + 3, "{after_loopback} takes {}, held on 127.0.0.1", next + 3);
        drop(on_loopback);
        let _on_any = UdpSocket::bind(("0.0.0.0", next + 5)).unwrap();
        let after_any = ports(&[first]);
        assert!(after_any > next + 5, "{after_any} takes {}, held on 0.0.0.0", next + 5);
    }

    #[test]
    fn one_player_s_smoothing_is_what_the_backends_are_told_of_that_player() {
        let app = auto_app();
        let agree = |app: &App| {
            let told = app.backend_smoothing().unwrap();
            for player in 1..=PLAYERS as u8 {
                assert_eq!(app.player_smoothing(player).unwrap(), (told.players.contains(&player), f64::from(told.amount)), "player {player}");
            }
            told
        };
        agree(&app);
        for (player, on) in [(1, true), (2, false), (3, true)] {
            app.change_settings(&Edit::Set { setting: Setting::TrackerSmoothingPlayer { player, on } }).unwrap();
        }
        app.change_settings(&Edit::Set { setting: Setting::TrackerSmoothingAmount(0.4) }).unwrap();
        let told = agree(&app);
        assert!(told.players.contains(&1) && !told.players.contains(&2) && told.players.contains(&3), "{:?}", told.players);
        assert_eq!(told.amount, 0.4);
    }
}
