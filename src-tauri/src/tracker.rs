// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The tracker's UDP ports, one for each player: when they are open, what the Tracker page
//! sees of them, and the games' relay ports each datagram is passed on to.

use std::sync::atomic::Ordering;
use std::time::{Duration, Instant};

use headstart_core::locale::Msg;
use headstart_core::opentrack::{Receiver, ReceiverState, Sample, LIVE_WINDOW};
use headstart_core::ports;
use serde::Serialize;
use tauri::{AppHandle, Manager, State};

use crate::{mouse_look, App};

/// Local players a game can have, each with a tracker of its own: player n sends to the
/// tracker port + n - 1, and Headstart passes it on to every game's relay port + n - 1.
pub const PLAYERS: usize = 8;

/// The tracker ports are open while they are wanted (`port_wanted`): not stopped by the
/// user and, with Auto head tracking on, only while something of Headstart's needs them. Otherwise they are
/// free for other programs.
pub struct Tracker {
    pub port: u16,
    /// One per player, from `port`.
    pub receivers: [Option<Receiver>; PLAYERS],
    /// Why a player's port could not be opened. `recheck_ports` tries again every few seconds.
    /// Player one's is also looked for, and kept, while Auto head tracking leaves the port closed
    /// (`look_at_port`), so the player hears of it before a game needs the port.
    pub errors: [Option<ports::PortError>; PLAYERS],
    pub stopped: bool,
    /// Auto head tracking opened the ports only for the Tracker page's lease.
    pub for_page: bool,
}

impl Tracker {
    pub fn new(port: u16) -> Self {
        Tracker { port, receivers: Default::default(), errors: Default::default(), stopped: false, for_page: false }
    }

    /// Takes every receiver out, already told to stop, and forgets the errors. The caller
    /// drops what this returns once the tracker lock is let go: the threads take up to 200 ms
    /// to join.
    #[must_use = "the receivers join when dropped, which should be outside the tracker lock"]
    pub fn close(&mut self) -> Vec<Receiver> {
        self.errors = Default::default();
        self.for_page = false;
        let old: Vec<Receiver> = self.receivers.iter_mut().filter_map(Option::take).collect();
        old.iter().for_each(Receiver::stop_soon);
        old
    }

    pub fn view(&self) -> TrackerView {
        TrackerView {
            port: self.port,
            error: self.errors[0].clone(),
            stopped: self.stopped,
            for_page: self.for_page,
            idle: self.idle(),
            state: self.receivers[0].as_ref().map(Receiver::state),
            players: (1..PLAYERS)
                .map(|n| {
                    let state = self.receivers[n].as_ref().map(Receiver::state);
                    PlayerView {
                        player: n + 1,
                        port: self.port.saturating_add(n as u16),
                        live: state.as_ref().is_some_and(|s| s.live),
                        short_datagrams: state.as_ref().map_or(0, |s| s.short_datagrams),
                        error: self.errors[n].clone(),
                    }
                })
                .collect(),
            smoothing_error: None,
        }
    }

    /// Auto head tracking has the port closed: nothing of Headstart's needs it.
    fn idle(&self) -> bool {
        !self.stopped && self.receivers[0].is_none() && self.errors[0].is_none()
    }

    /// What the tray shows, without the Tracker page's whole view.
    pub fn glance(&self) -> Glance {
        Glance {
            port: self.port,
            stopped: self.stopped,
            idle: self.idle(),
            error: self.errors[0].as_ref().map(|e| e.kind),
            live: self.receivers[0].as_ref().and_then(Receiver::latest).is_some_and(|(_, at, _)| at.elapsed() < LIVE_WINDOW),
            port_failed: self.errors.iter().any(Option::is_some),
        }
    }
}

/// What the tray shows of the tracker.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Glance {
    pub port: u16,
    pub stopped: bool,
    pub idle: bool,
    /// Why player one's port could not be opened.
    pub error: Option<ports::PortErrorKind>,
    /// Player one's tracker was heard within `LIVE_WINDOW`, as `ReceiverState::live`.
    pub live: bool,
    /// A player's port could not be opened, which the Tracker page's Try again binds again.
    pub port_failed: bool,
}

#[derive(Serialize)]
pub struct TrackerView {
    pub port: u16,
    pub error: Option<ports::PortError>,
    pub stopped: bool,
    /// Auto head tracking holds the port only because the Tracker page is in front.
    pub for_page: bool,
    /// Auto head tracking has the port closed: nothing of Headstart's needs it.
    pub idle: bool,
    /// Player one's tracker.
    pub state: Option<ReceiverState>,
    /// Players two to eight.
    pub players: Vec<PlayerView>,
    /// Why the tracker smoothing did not reach a game's file.
    pub smoothing_error: Option<Msg>,
}

#[derive(Serialize)]
pub struct PlayerView {
    player: usize,
    port: u16,
    live: bool,
    /// Datagrams too short to be a packet, dropped.
    short_datagrams: u64,
    error: Option<ports::PortError>,
}

/// How long the Tracker page's last `hold_tracker_port` keeps the port open with Auto head tracking on.
const LEASE: Duration = Duration::from_secs(5);

/// Whether the tracker's port should be open. With Auto head tracking on it stays free for a head tracking
/// mod of the player's own until something of Headstart's needs it: a game it turned on, mouse
/// look, the webcam, or the Tracker page in front with a fresh lease. Stop wins over all.
fn port_wanted(stopped: bool, auto: bool, games: bool, looking: bool, webcam: bool, leased: bool) -> bool {
    !stopped && (!auto || games || looking || webcam || leased)
}

/// Why `port` cannot be opened now, None when it can.
fn port_error(port: u16) -> Option<ports::PortError> {
    std::net::UdpSocket::bind(("0.0.0.0", port)).err().map(|e| ports::explain(port, &e))
}

impl App {
    /// The Tracker page asked for the port in the last `LEASE`, and Headstart's window has the
    /// focus: in the tray, minimised or behind a game, the page holds nothing. A lease
    /// found expired is forgotten, so `auto::step` stops reconciling for it.
    fn leased(&self) -> bool {
        let mut lease = self.tracker_lease.lock();
        if lease.is_some_and(|at| at.elapsed() >= LEASE) {
            *lease = None;
        }
        lease.is_some() && self.window_focused.load(Ordering::Relaxed)
    }

    /// Opens or closes the tracker's port to match the settings and the games running,
    /// and points it at every game's relay port.
    pub fn reconcile(&self) {
        let _one = self.reconciling.lock();
        self.reconcile_held();
    }

    /// Looks again at each port that could not be opened, then opens the free ones that are
    /// wanted. An error stays until its port is free, so the page never sees it come and go.
    /// Receivers that are open stay open, so a live player keeps tracking.
    pub fn retry_ports(&self) {
        let _one = self.reconciling.lock();
        {
            let mut t = self.tracker.lock();
            for n in 0..PLAYERS {
                if t.errors[n].is_some() {
                    t.errors[n] = port_error(t.port + n as u16);
                }
            }
        }
        self.reconcile_held();
    }

    /// Says what keeps player one's port from opening while nothing has it open, by binding it
    /// for a moment. The caller holds `reconciling`.
    fn look_at_port(&self) {
        if self.ready().is_err() {
            return;
        }
        let mut t = self.tracker.lock();
        if !t.stopped && t.receivers[0].is_none() {
            t.errors[0] = port_error(t.port);
        }
    }

    /// `reconcile`, and a look at the port where that leaves it closed: as Headstart starts.
    pub fn open_or_look(&self) {
        let _one = self.reconciling.lock();
        self.reconcile_held();
        self.look_at_port();
    }

    /// `retry_ports` while a port could not be opened, so tracking starts, and the warning
    /// goes, once the program in the way has closed.
    pub fn recheck_ports(&self) {
        let failed = self.tracker.lock().errors.iter().any(Option::is_some);
        if failed {
            self.retry_ports();
        }
    }

    /// Closes the tracker's port with `change` made to it under the tracker lock, joins the old
    /// receivers outside it, and reconciles, all as one reconcile.
    pub fn reopen(&self, change: impl FnOnce(&mut Tracker)) {
        let _one = self.reconciling.lock();
        let old = {
            let mut t = self.tracker.lock();
            change(&mut t);
            t.close()
        };
        drop(old);
        self.reconcile_held();
        self.look_at_port();
    }

    /// `reconcile` for a caller holding `reconciling`.
    pub fn reconcile_held(&self) {
        let looking = self.mouse_look.lock().as_ref().is_some_and(mouse_look::Runner::running);
        let tracker_port = self.tracker.lock().port;
        // A webcam waiting to come back after another tracker hears it go quiet through the port.
        let waiting = self.webcam_auto.lock().waiting();
        let webcam = waiting || self.webcam.lock().as_ref().is_some_and(|r| r.feeds_headstart(tracker_port));
        let read = self.settings_with(|file| {
            self.shaping.follow(file);
            file.auto_on()
        });
        let auto = match read {
            Ok(auto) => auto,
            Err(_) => {
                let old = self.tracker.lock().close();
                drop(old);
                return;
            }
        };
        self.write_smoothing();
        let relays: Vec<u16> = self.relays.lock().values().map(|r| r.port).collect();
        let leased = self.leased();
        let mut t = self.tracker.lock();
        if !port_wanted(t.stopped, auto, !relays.is_empty(), looking, webcam, leased) {
            let taken = t.errors[0].take();
            let old = t.close();
            if !t.stopped {
                t.errors[0] = taken;
            }
            drop(t);
            drop(old);
            return;
        }
        t.for_page = !port_wanted(t.stopped, auto, !relays.is_empty(), looking, webcam, false);
        for n in 0..PLAYERS {
            // A game on one of the last ports has no port for the players past 65535.
            let forward: Vec<u16> = relays.iter().filter_map(|p| p.checked_add(n as u16)).collect();
            if let Some(r) = &t.receivers[n] {
                r.set_forward(forward);
            } else if t.errors[n].is_none() {
                let port = t.port + n as u16;
                // The response is player one's own.
                let opened = if n == 0 { Receiver::start_shaped(port, forward, self.shaping.shape()) } else { Receiver::start(port, forward) };
                match opened {
                    Ok(r) => t.receivers[n] = Some(r),
                    Err(e) => t.errors[n] = Some(ports::explain(port, &e)),
                }
            }
        }
    }

    /// Player `n`'s pose as Headstart shows and turns it: smoothed as the games smooth it when
    /// the player's switch is on, as it arrived otherwise.
    pub fn pose(&self, n: usize) -> Option<Sample> {
        let (on, amount) = self.player_smoothing((n + 1) as u8).ok()?;
        let t = self.tracker.lock();
        let receiver = t.receivers[n].as_ref()?;
        self.views.lock().players[n].take_from(receiver, on, amount)
    }

    /// The Tracker page's view, with player one's pose as Headstart shows it.
    fn tracker_view(&self) -> TrackerView {
        let mut view = self.tracker.lock().view();
        if let Some(state) = &mut view.state {
            state.pose = self.pose(0).map(|s| s.pose);
        }
        view.smoothing_error = self.smoothing_error.lock().clone();
        view
    }
}

/// The Tracker page asks for the port every 2 s while it shows, so a phone or OpenTrack can be
/// checked with Auto head tracking on. Runs off the main thread: reconcile can join old receivers.
#[tauri::command]
pub async fn hold_tracker_port(app: AppHandle) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        state.ready()?;
        *state.tracker_lease.lock() = Some(Instant::now());
        state.reconcile();
        Ok(())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
pub fn tracker_state(state: State<'_, App>) -> Result<TrackerView, String> {
    state.ready()?;
    Ok(state.tracker_view())
}

/// Stopping closes the tracker's port so another program can have it. Games Headstart
/// turned on keep the backend loaded and hear nothing until tracking starts again.
/// Runs off the main thread: reconcile can write the tracker smoothing into games' files.
#[tauri::command]
pub async fn set_tracking(app: AppHandle, on: bool) -> Result<TrackerView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        state.ready()?;
        state.reopen(|t| t.stopped = !on);
        Ok(state.tracker_view())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Try again after a port could not be opened: binds again each port that failed.
#[tauri::command]
pub async fn retry_tracker(app: AppHandle) -> Result<TrackerView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        state.ready()?;
        state.retry_ports();
        Ok(state.tracker_view())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::auto_app;

    fn open(app: &App) -> bool {
        let t = app.tracker.lock();
        assert!(t.errors.iter().all(Option::is_none), "{:?}", t.errors);
        t.receivers.iter().all(Option::is_some)
    }

    fn lease(app: &App, age: Duration) {
        *app.tracker_lease.lock() = Some(Instant::now() - age);
    }

    #[test]
    fn the_port_is_wanted_for_a_game_mouse_look_the_webcam_or_a_lease_in_auto_mode_and_never_once_stopped() {
        assert!(!port_wanted(false, true, false, false, false, false));
        assert!(port_wanted(false, false, false, false, false, false));
        for i in 0..4 {
            let on = |n| i == n;
            assert!(port_wanted(false, true, on(0), on(1), on(2), on(3)));
            assert!(!port_wanted(true, true, on(0), on(1), on(2), on(3)));
        }
        assert!(!port_wanted(true, false, false, false, false, false));
    }

    #[test]
    fn a_fresh_lease_with_the_window_focused_opens_the_port_and_an_expired_one_closes_it() {
        let app = auto_app();
        app.reconcile();
        assert!(!open(&app));
        lease(&app, Duration::ZERO);
        app.reconcile();
        assert!(open(&app));
        assert!(app.tracker.lock().for_page);
        lease(&app, LEASE + Duration::from_millis(1));
        app.reconcile();
        assert!(app.tracker.lock().receivers.iter().all(Option::is_none));
        assert!(app.tracker_lease.lock().is_none(), "an expired lease is kept");
    }

    #[test]
    fn a_port_taken_before_anything_needs_it_is_said_until_it_is_free() {
        let app = auto_app();
        let port = app.tracker.lock().port;
        let failed = || app.tracker.lock().view().error.map(|e| e.port);
        app.open_or_look();
        assert_eq!(failed(), None);
        assert!(app.tracker.lock().view().idle, "the look left the port open");

        let holder = std::net::UdpSocket::bind(("0.0.0.0", port)).unwrap();
        app.open_or_look();
        assert_eq!(failed(), Some(port));
        assert!(!app.tracker.lock().view().idle && app.tracker.lock().glance().error.is_some());
        for look in [App::reconcile, App::retry_ports, App::recheck_ports] {
            look(&app);
            assert_eq!(failed(), Some(port), "the port is still taken");
        }
        // The Tracker page asks for the port, and is left again.
        lease(&app, Duration::ZERO);
        app.reconcile();
        lease(&app, LEASE + Duration::from_millis(1));
        app.reconcile();
        assert_eq!(failed(), Some(port));

        app.reopen(|t| t.stopped = true);
        assert_eq!(failed(), None, "tracking is stopped");
        app.reopen(|t| t.stopped = false);
        assert_eq!(failed(), Some(port));

        drop(holder);
        app.recheck_ports();
        assert_eq!(failed(), None);
        assert!(app.tracker.lock().view().idle);
    }

    #[test]
    fn tracking_starts_by_itself_once_the_program_holding_a_wanted_port_closes() {
        let app = auto_app();
        let port = app.tracker.lock().port;
        let holders = [0, 2].map(|n| std::net::UdpSocket::bind(("0.0.0.0", port + n)).unwrap());
        lease(&app, Duration::ZERO);
        app.reconcile();
        assert_eq!([0, 1, 2].map(|n| app.tracker.lock().errors[n].is_some()), [true, false, true]);
        drop(holders);
        app.recheck_ports();
        assert!(open(&app));
    }

    #[test]
    fn a_changed_port_is_looked_at_as_it_changes() {
        let app = auto_app();
        let port = app.tracker.lock().port;
        let _holder = std::net::UdpSocket::bind(("0.0.0.0", port + 1)).unwrap();
        app.reopen(|t| t.port = port + 1);
        assert_eq!(app.tracker.lock().view().error.map(|e| e.port), Some(port + 1));
        app.reopen(|t| t.port = port);
        assert!(app.tracker.lock().view().error.is_none());
    }

    #[test]
    fn a_game_on_one_of_the_last_ports_is_sent_only_the_players_whose_ports_exist() {
        let app = auto_app();
        let smoothing = Some(app.backend_smoothing().unwrap());
        app.relays.lock().insert(1, crate::relays::Relay { port: 65534, file: std::path::PathBuf::from("x.ini"), smoothing, vr_full_size: false, seated: false });
        app.reconcile();
        assert!(open(&app));
        let t = app.tracker.lock();
        let forwards: Vec<Vec<u16>> = t.receivers.iter().map(|r| r.as_ref().unwrap().state().forward_ports).collect();
        assert_eq!(forwards[..3], [vec![65534], vec![65535], vec![]]);
    }

    #[test]
    fn the_response_shapes_player_ones_tracker_and_no_other_players_and_the_card_shows_it() {
        let app = auto_app();
        let change = |json: &str| {
            app.change_settings(&serde_json::from_str(json).unwrap()).map_err(|e| e.message).unwrap();
        };
        change(r#"{"kind":"set","setting":{"key":"webcam_response_sensitivity","value":{"axis":"yaw","value":2.0}}}"#);
        change(r#"{"kind":"set","setting":{"key":"tracker_response","value":true}}"#);
        lease(&app, Duration::ZERO);
        app.reconcile();
        assert!(open(&app));
        assert_eq!(crate::webcam::poses(&app).unwrap(), None);
        let port = app.tracker.lock().port;
        let sender = std::net::UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let sent: Vec<u8> = [1.0f64, 2.0, 3.0, 10.0, 20.0, 30.0].iter().flat_map(|v| v.to_le_bytes()).collect();
        let yaw = |player: u16| {
            sender.send_to(&sent, ("127.0.0.1", port + player - 1)).unwrap();
            let start = Instant::now();
            loop {
                if let Some((pose, ..)) = app.tracker.lock().receivers[usize::from(player) - 1].as_ref().unwrap().latest() {
                    return pose.yaw;
                }
                assert!(start.elapsed() < Duration::from_secs(5), "player {player}'s pose never arrived");
                std::thread::sleep(Duration::from_millis(2));
            }
        };
        assert_eq!((yaw(1), yaw(2)), (20.0, 10.0));
        let shown = crate::webcam::poses(&app).unwrap().unwrap();
        assert_eq!((shown.head.yaw, shown.sent.yaw), (10.0, 20.0));
    }

    #[test]
    fn what_reaches_the_port_after_player_ones_goes_to_player_twos_port_in_the_game() {
        use std::net::{Ipv4Addr, UdpSocket};
        // A game's player one and player two ports, side by side as a backend opens them.
        let (one, two) = loop {
            let one = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
            let next = one.local_addr().unwrap().port().checked_add(1);
            if let Some(two) = next.and_then(|p| UdpSocket::bind((Ipv4Addr::LOCALHOST, p)).ok()) {
                break (one, two);
            }
        };
        let app = auto_app();
        let smoothing = Some(app.backend_smoothing().unwrap());
        let relay = one.local_addr().unwrap().port();
        app.relays.lock().insert(1, crate::relays::Relay { port: relay, file: std::path::PathBuf::from("x.ini"), smoothing, vr_full_size: false, seated: false });
        app.reconcile();
        assert!(open(&app));
        let tracker = app.tracker.lock().port;
        let packet = |yaw: f64| -> Vec<u8> { [0.0, 0.0, 0.0, yaw, 0.0, 0.0].iter().flat_map(|d: &f64| d.to_le_bytes()).collect() };
        let sender = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        for s in [&one, &two] {
            s.set_nonblocking(true).unwrap();
        }
        // Both send over and over, as trackers do: Windows can drop a datagram that arrives just as
        // the receiver's read times out, so one sent into silence may never be passed on.
        let mut heard = [0, 0];
        let mut buf = [0u8; 128];
        let started = Instant::now();
        while heard.iter().any(|n| *n < 5) {
            assert!(started.elapsed() < Duration::from_secs(10), "datagrams at the game's player one and two ports after 10 s: {heard:?}");
            for (n, yaw) in [(0, -10.0), (1, 20.0)] {
                sender.send_to(&packet(yaw), (Ipv4Addr::LOCALHOST, tracker + n)).unwrap();
            }
            std::thread::sleep(Duration::from_millis(10));
            for (n, (game, yaw)) in [(&one, -10.0), (&two, 20.0)].into_iter().enumerate() {
                while let Ok((len, _)) = game.recv_from(&mut buf) {
                    assert_eq!(buf[..len], packet(yaw)[..], "another player's tracker reached player {}'s port", n + 1);
                    heard[n] += 1;
                }
            }
        }
    }

    #[test]
    fn a_window_without_the_focus_holds_nothing_and_stop_wins_over_a_lease() {
        let app = auto_app();
        lease(&app, Duration::ZERO);
        app.window_focused.store(false, Ordering::Relaxed);
        app.reconcile();
        assert!(!open(&app));
        app.window_focused.store(true, Ordering::Relaxed);
        app.reopen(|t| t.stopped = true);
        assert!(!open(&app));
    }

    #[test]
    fn closing_joins_the_receivers_with_the_tracker_lock_free() {
        use std::net::{Ipv4Addr, UdpSocket};
        let app = std::sync::Arc::new(auto_app());
        // Receivers that look at their stop flag only on a datagram or after 600 s, so no join
        // can finish until the test sends one.
        let (port, ended) = {
            let mut t = app.tracker.lock();
            let mut ended = Vec::new();
            for n in 0..PLAYERS {
                let (r, e) = Receiver::start_waking_every(t.port + n as u16, Vec::new(), Duration::from_secs(600)).unwrap();
                t.receivers[n] = Some(r);
                ended.push(e);
            }
            (t.port, ended)
        };
        let (closed, closing) = std::sync::mpsc::channel();
        let closer = {
            let app = app.clone();
            std::thread::spawn(move || {
                app.reconcile();
                closed.send(()).unwrap();
            })
        };
        let bound = Duration::from_secs(30);
        let started = Instant::now();
        loop {
            let t = app.tracker.try_lock_for(bound).expect("the tracker lock was held for 30 s while the receivers joined");
            if t.receivers.iter().all(Option::is_none) {
                break;
            }
            drop(t);
            assert!(started.elapsed() < bound, "the closing reconcile had not taken the receivers out after 30 s");
            std::thread::yield_now();
        }
        // Player one's receiver is joined first and is left waiting. The others are woken now,
        // and each stops only if it was told to before that first join.
        let waker = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        for n in 1..PLAYERS {
            waker.send_to(&[0], (Ipv4Addr::LOCALHOST, port + n as u16)).unwrap();
        }
        for (n, ended) in ended.iter().enumerate().skip(1) {
            assert_eq!(
                ended.recv_timeout(bound),
                Err(std::sync::mpsc::RecvTimeoutError::Disconnected),
                "player {}'s receiver had not stopped 30 s after its datagram while player one's was still joining: not all were told to stop before the first join",
                n + 1
            );
        }
        assert!(closing.try_recv().is_err(), "the closing reconcile ended before player one's receiver was sent a datagram");
        assert!(
            app.tracker.try_lock_for(bound).is_some(),
            "the tracker lock was held for 30 s while player one's receiver joined"
        );
        waker.send_to(&[0], (Ipv4Addr::LOCALHOST, port)).unwrap();
        closing.recv_timeout(bound).expect("the closing reconcile had not ended 30 s after every receiver was sent a datagram");
        closer.join().unwrap();
    }

    #[test]
    fn a_reconcile_that_opens_the_port_while_another_joins_binds_once_the_joins_are_done() {
        let app = std::sync::Arc::new(auto_app());
        lease(&app, Duration::ZERO);
        app.reconcile();
        assert!(open(&app));
        *app.tracker_lease.lock() = None;
        let closing = {
            let app = app.clone();
            std::thread::spawn(move || app.reconcile())
        };
        let started = Instant::now();
        while !(app.reconciling.is_locked() && app.tracker.lock().receivers[0].is_none()) {
            assert!(started.elapsed() < Duration::from_secs(2), "the closing reconcile never started");
            std::thread::yield_now();
        }
        lease(&app, Duration::ZERO);
        app.reconcile();
        closing.join().unwrap();
        assert!(open(&app), "the port came back with an error or not at all");
    }
}
