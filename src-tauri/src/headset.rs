// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Games in a VR headset (headstart_headset), while VR is on and a game has head tracking on, in one
//! of two ways.
//!
//! Through SteamVR the game's picture is on a screen in the headset. The headset is then player
//! one's tracker: its poses go to HeadStart's own tracker port, as the webcam's do, and the webcam
//! stops for it as it stops for any other tracker. The headset gives way to another tracker by the
//! webcam's own rule: HeadStart cannot stop one, and with both sending the view would jump between
//! them.
//!
//! Through OpenXR the player is inside the game, which draws from where HeadStart says the head is
//! and from no tracker, so nothing goes to the tracker port. The webcam stops all the same.

#[cfg(target_os = "linux")]
mod proton;

#[cfg(windows)]
use std::collections::BTreeMap;
#[cfg(windows)]
use std::net::Ipv4Addr;
use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use headshot::give_way::{self, GiveWay};
use headstart_core::process;
#[cfg(target_os = "linux")]
use headstart_headset::proton::State as Inside;
use headstart_headset::screen::State as Screen;
#[cfg(windows)]
use headstart_headset::vr::{Resolution, State as Inside, Told, Vr};
use headstart_headset::{vrpath, Headset};
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::priority::HighPriority;
use crate::vr::Mode;
use crate::{applog, webcam, App};

/// How games come into the headset.
#[derive(Debug, Clone, Copy, PartialEq)]
enum Way {
    /// On a screen through SteamVR, with the poses sent to this address.
    Screen(SocketAddr),
    /// With the player inside the game, through OpenXR.
    Inside,
}

/// What holds the headset.
enum Holder {
    #[cfg(target_os = "linux")]
    Proton(proton::Session),
    #[cfg_attr(not(windows), allow(dead_code, reason = "only Windows starts an OpenVR overlay"))]
    Screen(Headset),
    #[cfg(windows)]
    Inside(Vr),
}

impl Holder {
    fn needs_restart(&self, wanted: &Wanted) -> bool {
        if self.way() != wanted.way {
            return true;
        }
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(session) => session.pid != wanted.games[0],
            _ => false,
        }
    }

    fn way(&self) -> Way {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => Way::Inside,
            Holder::Screen(h) => Way::Screen(h.target()),
            #[cfg(windows)]
            Holder::Inside(_) => Way::Inside,
        }
    }

    fn games(&self, games: Vec<u32>) {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => {},
            Holder::Screen(h) => h.games(games),
            #[cfg(windows)]
            Holder::Inside(vr) => vr.games(games),
        }
    }

    /// What to say in the headset of the games that will have no picture for it. SteamVR shows its own
    /// surroundings meanwhile.
    #[cfg(windows)]
    fn notices(&self, notices: BTreeMap<u32, String>, told: &Told) {
        match self {
            Holder::Screen(_) => {}
            Holder::Inside(vr) => vr.notices(notices, told),
        }
    }

    /// How large a game draws the player's view, and which ones Automatic is not for. SteamVR's screen shows the game's own
    /// picture.
    #[cfg(windows)]
    fn draw_at(&self, resolution: Resolution, full_size: Vec<u32>) {
        match self {
            Holder::Screen(_) => {}
            Holder::Inside(vr) => vr.draw_at(resolution, full_size),
        }
    }

    /// How much higher the player looks from, in centimetres, and the games that is not for.
    #[cfg(windows)]
    fn raise(&self, cm: u8, seated: Vec<u32>) {
        match self {
            Holder::Screen(_) => {}
            Holder::Inside(vr) => vr.raise(cm, seated),
        }
    }

    #[cfg(windows)]
    fn turn_at(&self, degrees: u32) {
        match self {
            Holder::Screen(_) => {}
            Holder::Inside(vr) => vr.turn_at(degrees),
        }
    }

    /// Which window the player is in, with more than one game open.
    #[cfg(windows)]
    fn front(&self, pid: u32) {
        match self {
            Holder::Screen(_) => {}
            Holder::Inside(vr) => vr.front(pid),
        }
    }

    fn shown(&self) -> Option<u32> {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => match h.view() { HeadsetView::Inside { pid } | HeadsetView::OnScreen { pid } => Some(pid), _ => None },
            Holder::Screen(h) => match h.state() {
                Screen::Showing(pid) => Some(pid),
                _ => None,
            },
            #[cfg(windows)]
            Holder::Inside(vr) => match vr.state() {
                Inside::Inside(pid) | Inside::Flat(pid) | Inside::OnScreen(pid) => Some(pid),
                _ => None,
            },
        }
    }

    /// The player is inside the game it shows, or in a menu of that: no head tracker turns the view.
    fn inside(&self) -> bool {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => h.inside(),
            Holder::Screen(_) => false,
            #[cfg(windows)]
            Holder::Inside(vr) => matches!(vr.state(), Inside::Inside(_) | Inside::Flat(_)),
        }
    }

    /// Whether the headset's poses go to the tracker port.
    fn follow(&self, follow: bool) {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => {},
            Holder::Screen(h) => h.follow(follow),
            #[cfg(windows)]
            Holder::Inside(_) => {}
        }
    }

    /// Where its poses leave from.
    fn source(&self) -> Option<SocketAddr> {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => None,
            Holder::Screen(h) => Some(h.source()),
            #[cfg(windows)]
            Holder::Inside(_) => None,
        }
    }

    fn stop(&self) {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => h.stop(),
            Holder::Screen(h) => h.stop(),
            #[cfg(windows)]
            Holder::Inside(vr) => vr.stop(),
        }
    }

    fn ended(&mut self) -> bool {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => h.ended(),
            Holder::Screen(h) => h.ended(),
            #[cfg(windows)]
            Holder::Inside(vr) => vr.ended(),
        }
    }

    fn wait(&mut self, most: Duration) -> bool {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => h.wait(most),
            Holder::Screen(h) => h.wait(most),
            #[cfg(windows)]
            Holder::Inside(vr) => vr.wait(most),
        }
    }

    /// Whose software it is that does not answer.
    fn software(&self) -> &'static str {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => "the OpenXR runtime",
            Holder::Screen(_) => "SteamVR",
            #[cfg(windows)]
            Holder::Inside(_) => "the OpenXR runtime",
        }
    }

    fn not_answering(&self) -> HeadsetView {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(_) => HeadsetView::RuntimeNotAnswering,
            Holder::Screen(_) => HeadsetView::NotAnswering,
            #[cfg(windows)]
            Holder::Inside(_) => HeadsetView::RuntimeNotAnswering,
        }
    }

    fn view(&self, other_tracker: bool) -> HeadsetView {
        match self {
            #[cfg(target_os = "linux")]
            Holder::Proton(h) => h.view(),
            Holder::Screen(h) => HeadsetView::of(h.state(), other_tracker),
            #[cfg(windows)]
            Holder::Inside(vr) => HeadsetView::of_inside(vr.state()),
        }
    }
}

#[derive(Default)]
pub struct Slot {
    running: Option<Holder>,
    /// The one before, told to stop, and when. None starts beside it.
    ending: Option<(Holder, Instant)>,
    /// Why the last start failed, or has to wait, until one does not.
    failed: Option<HeadsetView>,
    turn: Turn,
    /// The game in the headset, while the list of games leaves it out: one that loads may have no
    /// window for a while. Never one HeadStart is done with.
    windowless: Option<u32>,
    /// The game whose window the player was last in, also while nothing is started yet.
    front: Option<u32>,
    /// When the headset last claimed player one ([`claimed_at`]).
    claimed_at: Option<Instant>,
    /// Held while the headset is player one's tracker, and while HeadStart draws its frames for the
    /// OpenXR runtime.
    priority: Option<HighPriority>,
    /// HeadStart is about to exit, so nothing starts again.
    closed: bool,
    /// VR was turned off since the last look, and may be on again by the next.
    turned_off: bool,
    #[cfg(windows)]
    no_picture: crate::no_picture::NoPicture,
    /// Which games the player has been told of there, until their processes have ended.
    #[cfg(windows)]
    told: Told,
}

impl Slot {
    pub fn tracking(&self) -> bool {
        self.turn.sending.is_some()
    }

    /// A game is in the headset.
    pub fn shows_a_game(&self) -> bool {
        self.shown().is_some()
    }

    fn shown(&self) -> Option<u32> {
        self.running.as_ref()?.shown()
    }

    /// The list of games has none of these any more, and nothing says HeadStart is done with them.
    pub fn left_out(&mut self, pids: &[u32]) {
        if let Some(pid) = self.shown().filter(|pid| pids.contains(pid)) {
            self.windowless = Some(pid);
        }
    }

    /// The game in the headset that the list of games leaves out.
    pub fn windowless(&self) -> Option<u32> {
        self.windowless.filter(|pid| self.shown() == Some(*pid))
    }

    /// VR was turned off: the next look leaves the headset, which the player may be turning off and on
    /// to have it start over.
    pub fn turned_off(&mut self) {
        self.turned_off = true;
    }

    /// HeadStart is done with this game, so it leaves the screen at the next look even though it
    /// still shares its picture.
    pub fn let_go(&mut self, pid: u32) {
        self.windowless = self.windowless.filter(|p| *p != pid);
    }
}

/// How long HeadStart's exit waits for SteamVR or the OpenXR runtime to be left.
const EXIT_WAIT: Duration = Duration::from_secs(2);
/// A headset that has not ended for this long is said to keep the next one waiting.
const LATE: Duration = Duration::from_secs(5);

/// How long the tracker port is listened to before the headset sends into it: a port just opened
/// has heard nobody yet.
const LISTEN: Duration = Duration::from_nanos(give_way::LIVE_NS as u64);

/// Whether the headset sends player one's head, or leaves it to a webcam or another tracker.
#[derive(Default)]
struct Turn {
    way: GiveWay,
    /// When another tracker was last heard. Kept here, as a port opened again forgets who sent.
    heard: Option<Instant>,
    /// The port's receiver, and since when it has listened.
    listening: Option<(u64, Instant)>,
    /// Since when the headset sends, None while it does not.
    sending: Option<Instant>,
    /// Another tracker sends the head in its place.
    other: bool,
}

/// What a look sees of the headset and player one's port.
#[derive(Clone, Copy)]
struct Seen {
    claims: bool,
    /// The port's receiver, None while the port is closed.
    receiver: Option<u64>,
    /// The player a running webcam feeds.
    webcam: Option<u8>,
    /// When the port last heard a sender that is not HeadStart's own.
    other_heard: Option<Instant>,
}

impl Turn {
    fn step(&mut self, now: Instant, seen: Seen) {
        self.heard = self.heard.max(seen.other_heard);
        let (at, heard) = (webcam::ns(now), self.heard.map(webcam::ns));
        if self.way.step(at, self.sending.map(webcam::ns), heard) == give_way::Act::Stop || !seen.claims || seen.webcam == Some(1) {
            self.sending = None;
        }
        self.listening = seen.receiver.map(|id| self.listening.filter(|(before, _)| *before == id).unwrap_or((id, now)));
        self.other = seen.claims && self.sending.is_none() && (self.way.gave_way() || give_way::other_sending_lately(at, heard));
        let listened = self.listening.is_some_and(|(_, since)| now.duration_since(since) >= LISTEN);
        if seen.claims && seen.webcam != Some(1) && !self.other && listened {
            self.sending.get_or_insert(now);
        }
    }
}

#[derive(Debug, PartialEq)]
struct Wanted {
    way: Way,
    games: Vec<u32>,
    #[cfg(windows)]
    resolution: Resolution,
    #[cfg(target_os = "linux")]
    percent: Option<u32>,
    /// Those of the games that Automatic is not for.
    full_size: Vec<u32>,
    turn_at: u32,
    /// In centimetres.
    height: u8,
    /// Those of the games that the height is not for.
    seated: Vec<u32>,
}

/// None while nothing is to be shown in a headset.
fn wanted(state: &App) -> Option<Wanted> {
    let vr = state.settings_with(|f| f.vr()).ok()?;
    if !vr.enabled {
        return None;
    }
    #[cfg(target_os = "linux")]
    let way = Way::Inside;
    #[cfg(windows)]
    let way = match vr.mode {
        Mode::Screen => Way::Screen((Ipv4Addr::LOCALHOST, state.tracker.lock().port).into()),
        Mode::Inside => Way::Inside,
    };
    let mut games: Vec<u32> = state.relays.lock().keys().copied().collect();
    games.extend(state.headset.lock().windowless().filter(|pid| !games.contains(pid)));
    #[cfg(target_os = "linux")]
    {
        games.retain(|pid| process::build(*pid) == headstart_core::scs::Build::Windows);
        let front = state.headset.lock().front;
        games.sort_by_key(|pid| (Some(*pid) != front, *pid));
    }
    // Within the literal, the first of two locks would still be held at the second.
    let those = |is: fn(&crate::relays::Relay) -> bool| -> Vec<u32> { state.relays.lock().iter().filter(|(_, r)| is(r)).map(|(pid, _)| *pid).collect() };
    let (full_size, seated) = (those(|r| r.vr_full_size), those(|r| r.seated));
    (!games.is_empty()).then_some(Wanted {
        way,
        games,
        #[cfg(windows)]
        resolution: if vr.automatic_resolution { Resolution::Automatic } else { Resolution::Percent(vr.resolution) },
        #[cfg(target_os = "linux")]
        percent: (!vr.automatic_resolution).then_some(vr.resolution),
        full_size,
        turn_at: vr.turn_at,
        height: vr.height,
        seated,
    })
}

/// The headset is to be player one's tracker: a game is on SteamVR's screen, the player has it
/// followed, and the tracker port is open for its poses. The webcam stops for it even while
/// the headset itself waits for another tracker, which it follows once that one goes quiet.
fn claims(state: &App) -> bool {
    let on_screen = |slot: &Slot| matches!(slot.running, Some(Holder::Screen(_))) && slot.shows_a_game();
    state.settings_with(|f| f.vr().headset_tracking).unwrap_or(false) && on_screen(&state.headset.lock()) && state.tracker.lock().receivers[0].is_some()
}

/// When the headset last had the say over player one's head, `now` while it does: as their tracker,
/// or with the player inside a game. The webcam counts it as heard then, as it does another
/// tracker, so that it does not start while the headset has let go only for a moment: for a new
/// tracker port, or SteamVR joined again.
pub fn claimed_at(state: &App, now: Instant) -> Option<Instant> {
    let claims = claims(state);
    let mut slot = state.headset.lock();
    if claims || slot.running.as_ref().is_some_and(Holder::inside) {
        slot.claimed_at = Some(now);
    }
    slot.claimed_at
}

/// One look, from the auto thread: after Auto webcam's, which stops a webcam the headset takes
/// over from.
pub fn step(state: &App) {
    step_with(state, start);
}

fn step_with(state: &App, start: impl FnOnce(&Wanted) -> Result<Holder, String>) {
    {
        let listed: Vec<u32> = state.relays.lock().keys().copied().collect();
        let mut slot = state.headset.lock();
        slot.windowless = slot.windowless().filter(|pid| !listed.contains(pid));
        if let Some(pid) = process::foreground_pid().filter(|pid| listed.contains(pid)) {
            slot.front = Some(pid);
        }
    }
    let wanted = wanted(state);
    {
        let mut slot = state.headset.lock();
        let off = std::mem::take(&mut slot.turned_off);
        #[cfg(windows)]
        if off {
            slot.told.look_again();
        }
        if off || slot.running.as_ref().is_some_and(|h| wanted.as_ref().is_none_or(|w| h.needs_restart(w))) {
            slot.stop(state);
        }
        if slot.ending.as_mut().is_some_and(|(h, _)| h.ended()) {
            slot.ending = None;
        }
    }
    if wanted.is_none() {
        state.headset.lock().failed = None;
    }
    #[cfg(windows)]
    let notices = notices(state, wanted.as_ref());
    if let Some(wanted) = wanted {
        let mut slot = state.headset.lock();
        let ending = slot.ending.as_ref().map(|(h, since)| (since.elapsed(), h.software(), h.not_answering()));
        match &slot.running {
            Some(h) => {
                #[cfg(windows)]
                {
                    h.notices(notices, &slot.told);
                    h.draw_at(wanted.resolution, wanted.full_size);
                    h.turn_at(wanted.turn_at);
                    h.raise(wanted.height, wanted.seated);
                }
                #[cfg(target_os = "linux")]
                if let Holder::Proton(session) = h {
                    session.update(&wanted);
                }
                h.games(wanted.games);
                #[cfg(windows)]
                if let Some(pid) = slot.front {
                    h.front(pid);
                }
                if h.view(false) == HeadsetView::RuntimeNotAnswering {
                    applog::line_when_changed("headset", &format!("headset: {} does not answer", h.software()));
                } else {
                    applog::settled("headset");
                }
            }
            None if slot.closed => {}
            None => match ending {
                Some((since, ..)) if since < LATE => {}
                Some((_, software, view)) => {
                    applog::line_when_changed("headset", &format!("headset: {software} does not answer, so it cannot be left, and the headset is not taken again before that"));
                    slot.failed = Some(view);
                }
                None => match start(&wanted) {
                    Ok(h) => {
                        #[cfg(windows)]
                        {
                            h.draw_at(wanted.resolution, wanted.full_size.clone());
                            h.turn_at(wanted.turn_at);
                            h.raise(wanted.height, wanted.seated.clone());
                            if let Some(pid) = slot.front {
                                h.front(pid);
                            }
                        }
                        if let Some(from) = h.source() {
                            state.shaping.headset_started(from);
                        }
                        slot.running = Some(h);
                        slot.failed = None;
                        applog::settled("headset");
                    }
                    Err(e) => {
                        applog::line_when_changed("headset", &format!("headset: could not start: {e}"));
                        slot.failed = Some(HeadsetView::Failed { reason: e });
                    }
                },
            },
        }
    }
    let (before, after) = {
        let _one = webcam::STARTING.lock();
        let seen = seen(state);
        let mut slot = state.headset.lock();
        let before = (slot.tracking(), slot.turn.other);
        slot.turn.step(Instant::now(), seen);
        slot.follow();
        (before, (slot.tracking(), slot.turn.other))
    };
    if before.0 != after.0 {
        state.reconcile();
    }
    if before != after {
        applog::line(match after {
            (true, _) => "the headset is player one's head tracker",
            (false, true) => "the headset leaves player one's head to another tracker, which is sending to the tracker port",
            (false, false) => "the headset is not player one's head tracker now",
        });
    }
}

/// What to say in the headset of the games that will have no picture. Read with no lock of App's held.
#[cfg(windows)]
fn notices(state: &App, wanted: Option<&Wanted>) -> BTreeMap<u32, String> {
    let mut known = std::mem::take(&mut state.headset.lock().no_picture);
    let games = wanted.filter(|w| w.way == Way::Inside).map_or(&[][..], |w| &w.games);
    // One that cannot be asked about is there: it runs with rights HeadStart has not.
    let ended = |pid| process::wait_exit(pid, Duration::ZERO).unwrap_or(false);
    let notices = known.step(games, ended, |pid| {
        crate::games::last_status(state, pid).unwrap_or_else(|e| {
            applog::line_when_changed(&format!("no picture {pid}"), &format!("headset: what process {pid} says of 3D could not be read: {e}"));
            None
        })
    });
    let mut slot = state.headset.lock();
    slot.told.retain(|pid| known.knows(pid));
    slot.no_picture = known;
    notices
}

impl Slot {
    fn follow(&mut self) {
        let tracking = self.tracking();
        if let Some(h) = &self.running {
            h.follow(tracking);
        }
        let first = tracking || self.running.as_ref().is_some_and(|h| h.way() == Way::Inside && h.shown().is_some());
        if first != self.priority.is_some() {
            self.priority = first.then(HighPriority::take);
        }
    }

    /// Has the headset show no game any more and its software left, without waiting for it.
    fn stop(&mut self, state: &App) {
        if let Some(h) = self.running.take() {
            h.stop();
            if let Some(from) = h.source() {
                state.shaping.headset_ended(from);
            }
            self.ending = Some((h, Instant::now()));
        }
    }
}

/// Has the headset send nothing until the next look: a webcam is about to feed player one. The
/// caller holds the webcam's STARTING.
pub fn make_way(state: &App) {
    let mut slot = state.headset.lock();
    slot.turn.sending = None;
    slot.follow();
}

fn seen(state: &App) -> Seen {
    let claims = claims(state);
    let (port, receiver, other_heard) = {
        let t = state.tracker.lock();
        (t.port, t.receivers[0].as_ref().map(|r| r.id()), webcam::other_heard(&t, Some(1), |from, at| state.shaping.ours(from, at)))
    };
    let webcam = state.webcam.lock().as_ref().filter(|r| r.running()).and_then(|r| r.player(port));
    Seen { claims, receiver, webcam, other_heard }
}

/// Leaves the headset for good: HeadStart is about to exit, and the auto thread may still have a
/// look to come. Waits for that no longer than [`EXIT_WAIT`].
pub fn end(state: &App) {
    let ending = {
        let mut slot = state.headset.lock();
        slot.closed = true;
        slot.stop(state);
        slot.turn = Turn::default();
        slot.follow();
        slot.ending.take()
    };
    // Waits with no lock of App's held.
    if let Some((mut h, since)) = ending {
        if !h.wait(EXIT_WAIT) {
            applog::line(&format!("headset: {} does not answer, so HeadStart no longer waits to leave it", h.software()));
            state.headset.lock().ending = Some((h, since));
        }
    }
}

/// HeadStart did not exit after all: the update it was to exit for did not go in.
pub fn go_on(state: &App) {
    state.headset.lock().closed = false;
}

fn registry() -> Result<PathBuf, String> {
    Ok(vrpath::file_in(&dirs::data_local_dir().ok_or("Windows names no local app data folder")?))
}

#[cfg(windows)]
fn start(wanted: &Wanted) -> Result<Holder, String> {
    use headstart_headset::{picture::Mapped, steamvr::Installed, vr};
    let (games, log) = (wanted.games.clone(), Box::new(applog::line));
    match wanted.way {
        Way::Screen(target) => Headset::start(Installed::new(registry()?), Mapped::default(), target, games, log).map(Holder::Screen),
        Way::Inside => Vr::start(vr::installed, games, log).map(Holder::Inside),
    }
    .map_err(|e| e.to_string())
}

#[cfg(target_os = "linux")]
use proton::start;

/// What the VR settings say of the headset. `reason` is English: SteamVR's own, the OpenXR
/// runtime's, Windows' or HeadStart's.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum HeadsetView {
    /// The VR switch is off.
    Off,
    NotInstalled,
    NotRunning,
    Waiting,
    /// A game shows a picture, and the headset is not tracked yet.
    Untracked,
    /// With `other_tracker`, the headset is followed and another tracker sends the head in its place.
    Showing { pid: u32, other_tracker: bool },
    /// The game has another version of HeadStart loaded, whose picture this one cannot read.
    OtherVersion,
    /// SteamVR has not let go of the screen before, and none is put up beside it.
    NotAnswering,
    Failed { reason: String },
    /// Looking for the OpenXR runtime and the headset.
    Looking,
    /// No program on this PC is set up as its OpenXR runtime.
    NoRuntime,
    /// The OpenXR runtime finds no headset.
    NoHeadset,
    /// The headset is not worn, or shows something else.
    Resting,
    /// Nothing of HeadStart's is seen in the headset any more, with no word from the runtime.
    Unseen,
    /// The player closed HeadStart in the headset's own menu.
    Closed,
    /// The player stands inside the game.
    Inside { pid: u32 },
    /// The game's flat picture is on a screen in the headset, through OpenXR.
    OnScreen { pid: u32 },
    /// The game has no picture for the headset, which says so for a while.
    NoPicture { pid: u32 },
    /// The session was lost, and another is tried.
    Lost { reason: String },
    /// The OpenXR runtime does not come back from a call. A session it has not let go of keeps
    /// another from starting beside it.
    RuntimeNotAnswering,
}

impl HeadsetView {
    fn of(screen: Screen, other_tracker: bool) -> HeadsetView {
        match screen {
            Screen::NotInstalled => HeadsetView::NotInstalled,
            Screen::NotRunning => HeadsetView::NotRunning,
            Screen::Waiting => HeadsetView::Waiting,
            Screen::Untracked => HeadsetView::Untracked,
            Screen::Showing(pid) => HeadsetView::Showing { pid, other_tracker },
            Screen::OtherVersion(_) => HeadsetView::OtherVersion,
            Screen::Failed(reason) => HeadsetView::Failed { reason },
        }
    }

    fn of_inside(state: Inside) -> HeadsetView {
        match state {
            Inside::Starting => HeadsetView::Looking,
            Inside::NoRuntime => HeadsetView::NoRuntime,
            Inside::NoHeadset => HeadsetView::NoHeadset,
            Inside::Resting => HeadsetView::Resting,
            Inside::NotAnswering => HeadsetView::RuntimeNotAnswering,
            Inside::Unseen => HeadsetView::Unseen,
            Inside::Waiting => HeadsetView::Waiting,
            Inside::Untracked => HeadsetView::Untracked,
            Inside::Inside(pid) => HeadsetView::Inside { pid },
            Inside::Flat(pid) | Inside::OnScreen(pid) => HeadsetView::OnScreen { pid },
            Inside::NoPicture(pid) => HeadsetView::NoPicture { pid },
            Inside::Closed => HeadsetView::Closed,
            Inside::Lost(reason) => HeadsetView::Lost { reason },
            Inside::OtherVersion(_) => HeadsetView::OtherVersion,
            Inside::Failed(reason) => HeadsetView::Failed { reason },
        }
    }
}

fn view(state: &App, registry: impl FnOnce() -> Result<PathBuf, String>) -> Result<HeadsetView, String> {
    let vr = state.settings_with(|f| f.vr())?;
    if !vr.enabled {
        return Ok(HeadsetView::Off);
    }
    let slot = state.headset.lock();
    if let Some(h) = &slot.running {
        return Ok(h.view(slot.turn.other));
    }
    if let Some(failed) = slot.failed.clone() {
        return Ok(failed);
    }
    drop(slot);
    if !cfg!(windows) || vr.mode == Mode::Inside {
        return Ok(HeadsetView::Waiting);
    }
    before_a_game(&registry()?)
}

/// With no game on, SteamVR is only looked for, on the disk and among the running programs. An
/// OpenXR runtime is not asked before a game is on, as asking may start its programs.
fn before_a_game(registry: &Path) -> Result<HeadsetView, String> {
    match vrpath::runtime(registry) {
        Err(reason) => Ok(HeadsetView::Failed { reason }),
        Ok(None) => Ok(HeadsetView::NotInstalled),
        Ok(Some(_)) => Ok(if vrpath::server_runs()? { HeadsetView::Waiting } else { HeadsetView::NotRunning }),
    }
}

#[tauri::command]
pub async fn headset_state(app: AppHandle) -> Result<HeadsetView, String> {
    tauri::async_runtime::spawn_blocking(move || view(&app.state::<App>(), registry)).await.map_err(|e| e.to_string())?
}

#[cfg(all(test, windows))]
mod tests {
    use std::sync::atomic::Ordering;
    use std::sync::Arc;

    use headstart_headset::testing::{Playing, Running, TURNED};
    use headstart_headset::vr::game::{software_card, Drawn, Game, Process};
    use headstart_headset::vr::testing::{Runtime, FOV};

    use super::*;
    use crate::games::{follow_relays, tests::held_row, KeptAtListing};
    use crate::relays::Relay;
    use crate::settings::{Edit, Key, Setting};
    use crate::testing::{auto_app, free_ports};

    const GAME: u32 = 77;

    type Steamvr = headstart_headset::testing::Seen;

    fn set(app: &App, setting: Setting) {
        app.change_settings(&Edit::Set { setting }).unwrap();
    }

    /// VR on for a screen in the headset, with a game on.
    fn playing() -> App {
        let app = auto_app();
        set(&app, Setting::VrMode(Mode::Screen));
        set(&app, Setting::VrEnabled(true));
        turn_on(&app);
        app
    }

    fn turn_on(app: &App) {
        turn_on_game(app, GAME);
    }

    fn turn_on_game(app: &App, pid: u32) {
        let port = free_ports();
        let file = std::env::temp_dir().join(format!("headstart-headset-{}-{port}.ini", std::process::id()));
        app.relays.lock().insert(pid, Relay { port, file, smoothing: Some(app.backend_smoothing().unwrap()), vr_full_size: false, seated: false });
        app.reconcile();
    }

    fn until(what: &str, mut done: impl FnMut() -> bool) {
        let end = Instant::now() + Duration::from_secs(10);
        while !done() {
            assert!(Instant::now() < end, "waited ten seconds until {what}");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    /// One look at a SteamVR that runs, which starts at most once.
    fn look(app: &App, seen: &Arc<Steamvr>) {
        step_with(app, |w| {
            let Way::Screen(target) = w.way else { panic!("SteamVR was not wanted") };
            Headset::start(Running(seen.clone()), Playing(seen.clone()), target, w.games.clone(), Box::new(|_| {})).map(Holder::Screen).map_err(|e| e.to_string())
        });
    }

    fn until_shown(app: &App) {
        until("the game is on the screen", || app.headset.lock().shows_a_game());
    }

    /// Looks until the headset before has ended and another shows the game.
    fn until_shown_again(app: &App, seen: &Arc<Steamvr>) {
        until("the game is on the screen again", || {
            look(app, seen);
            app.headset.lock().shows_a_game()
        });
    }

    /// Looks until the headset has listened to the port and sends.
    fn until_tracking(app: &App, seen: &Arc<Steamvr>) {
        until("the headset tracks the head", || {
            look(app, seen);
            app.headset.lock().tracking()
        });
    }

    fn joined(seen: &Steamvr) -> bool {
        seen.joined.load(Ordering::SeqCst)
    }

    #[test]
    fn steamvr_is_looked_for_only_with_vr_on_for_a_screen_and_a_game_on() {
        let app = auto_app();
        let nothing = |app: &App| step_with(app, |w| panic!("looked for SteamVR: {w:?}"));
        turn_on(&app);
        nothing(&app);
        set(&app, Setting::VrMode(Mode::Screen));
        nothing(&app);
        set(&app, Setting::StereoEnabled(true));
        nothing(&app);
        set(&app, Setting::VrEnabled(true));
        assert_eq!(wanted(&app).map(|w| w.games), Some(vec![GAME]));
        app.relays.lock().clear();
        nothing(&app);
    }

    #[test]
    fn a_headset_with_a_game_on_its_screen_is_player_one_s_tracker_until_vr_goes_off() {
        let app = playing();
        set(&app, Setting::TrackerSmoothingPlayer { player: 1, on: true });
        let seen = Arc::new(Steamvr::default());
        assert_eq!(app.backend_smoothing().unwrap().players, [1]);
        look(&app, &seen);
        until_shown(&app);
        *seen.head.lock().unwrap() = TURNED;
        until_tracking(&app, &seen);
        assert!(app.backend_smoothing().unwrap().players.is_empty(), "the games smooth no headset");
        let yaw = |app: &App| app.tracker.lock().receivers[0].as_ref().unwrap().latest().map(|(p, ..)| p.yaw);
        until("a pose reaches the tracker port", || yaw(&app).is_some_and(|yaw| (yaw - 90.0).abs() < 1e-3));
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::Showing { pid: GAME, other_tracker: false }));

        set(&app, Setting::VrEnabled(false));
        look(&app, &seen);
        assert!(!app.headset.lock().tracking());
        until("SteamVR is left", || !joined(&seen));
        assert_eq!(app.backend_smoothing().unwrap().players, [1]);
        assert_eq!(view(&app, || panic!("VR is off")), Ok(HeadsetView::Off));
    }

    #[test]
    fn a_game_that_loads_for_half_a_minute_keeps_the_screen_and_the_webcam_off() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        until_tracking(&app, &seen);
        // Auto webcam's looks for the next half minute, and what they came to.
        let webcam_does = |from: Instant| {
            let mut auto = webcam::Auto::default();
            (0..30).map(|s| secs(from, f64::from(s))).map(|now| auto.step(now, webcam::look(&app, now).unwrap().seen)).find(|act| *act != webcam::Act::Nothing)
        };
        seen.stands_still.store(true, Ordering::SeqCst);
        std::thread::sleep(Duration::from_millis(1500));
        look(&app, &seen);
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::Showing { pid: GAME, other_tracker: false }));
        assert!(app.headset.lock().tracking());
        assert_eq!(webcam_does(Instant::now()), None);

        seen.took_back.store(true, Ordering::SeqCst);
        until("the screen comes down", || !app.headset.lock().shows_a_game());
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::Waiting));
        // From after the last of the looks above, which were ahead of the clock.
        assert_eq!(webcam_does(secs(Instant::now(), 30.0)), Some(webcam::Act::Start), "the headset is done with player one");
    }

    #[test]
    fn a_game_without_a_window_keeps_the_screen_until_it_takes_its_picture_back() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        follow_relays(&app, &KeptAtListing::of(&app), &mut []);
        assert!(app.relays.lock().is_empty(), "the list of games leaves it out");
        for _ in 0..3 {
            step_with(&app, |_| panic!("the one that shows the game was stopped"));
            assert!(app.headset.lock().shows_a_game());
        }
        seen.took_back.store(true, Ordering::SeqCst);
        until("the screen comes down", || !app.headset.lock().shows_a_game());
        step_with(&app, |_| panic!("no game is on"));
        until("SteamVR is left", || !joined(&seen));
    }

    #[test]
    fn a_game_headstart_has_stopped_leaves_the_headset_at_the_next_look_with_a_window_or_without() {
        let stop = |app: &App| assert!(app.stop_game(GAME), "anti-cheat was found in it, or TruckersMP");
        let stop_windowless = |app: &App| {
            follow_relays(app, &KeptAtListing::of(app), &mut []);
            step_with(app, |_| panic!("the one that shows the game was stopped"));
            assert!(app.headset.lock().shows_a_game());
            assert!(!app.stop_game(GAME), "its relay went with its row");
        };
        let held = |app: &App| follow_relays(app, &KeptAtListing::of(app), &mut [held_row(GAME)]);
        let held_after_no_window = |app: &App| {
            follow_relays(app, &KeptAtListing::of(app), &mut []);
            held(app);
        };
        let ways: [&dyn Fn(&App); 4] = [&stop, &stop_windowless, &held, &held_after_no_window];
        for (n, stopped) in ways.into_iter().enumerate() {
            let app = playing();
            let seen = Arc::new(Steamvr::default());
            look(&app, &seen);
            until_shown(&app);
            stopped(&app);
            step_with(&app, |_| panic!("no game is on"));
            assert!(!app.headset.lock().shows_a_game() && !claims(&app), "way {n}");
            until("SteamVR is left, and the game's process with it", || !joined(&seen));
        }
    }

    #[test]
    fn restarting_vr_or_the_game_preserves_the_steamvr_origin() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        let first = *seen.placed.lock().unwrap();
        *seen.head.lock().unwrap() = TURNED;

        set(&app, Setting::VrEnabled(false));
        look(&app, &seen);
        until("SteamVR is left", || !joined(&seen));
        set(&app, Setting::VrEnabled(true));
        until_shown_again(&app, &seen);
        follow_relays(&app, &KeptAtListing::of(&app), &mut []);
        look(&app, &seen);
        assert_eq!(*seen.placed.lock().unwrap(), first);

        app.stop_game(GAME);
        until("SteamVR is left", || {
            look(&app, &seen);
            !joined(&seen)
        });
        // Another game, which Windows gave the same process id.
        turn_on(&app);
        until_shown_again(&app, &seen);
        assert_eq!(*seen.placed.lock().unwrap(), first);
    }

    #[test]
    fn a_game_that_has_its_window_back_is_kept_by_the_list_alone_again() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        follow_relays(&app, &KeptAtListing::of(&app), &mut []);
        look(&app, &seen);
        turn_on(&app);
        look(&app, &seen);
        app.relays.lock().clear();
        step_with(&app, |_| panic!("no game is on"));
        assert!(!app.headset.lock().shows_a_game());
    }

    #[test]
    fn the_webcam_does_not_start_while_the_headset_changes_to_a_new_tracker_port() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        let mut auto = webcam::Auto::default();
        let from = Instant::now();
        let mut webcam_does = |s: f64| auto.step(secs(from, s), webcam::look(&app, secs(from, s)).unwrap().seen);
        for s in 0..20 {
            assert_eq!(webcam_does(f64::from(s)), webcam::Act::Nothing);
        }
        let port = free_ports();
        app.reopen(|t| t.port = port);
        step_with(&app, |_| panic!("started beside the one before"));
        assert!(!claims(&app));
        for s in [20.0, 21.0, 28.9] {
            assert_eq!(webcam_does(s), webcam::Act::Nothing, "{s}");
        }
        assert_eq!(webcam_does(29.1), webcam::Act::Start, "ten seconds after the headset last showed a game");
    }

    #[test]
    fn a_headset_that_is_not_followed_only_shows_the_game() {
        let app = playing();
        set(&app, Setting::VrHeadsetTracking(false));
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        look(&app, &seen);
        std::thread::sleep(LISTEN);
        look(&app, &seen);
        assert!(!claims(&app) && !app.headset.lock().tracking());
        std::thread::sleep(Duration::from_millis(100));
        assert!(app.tracker.lock().receivers[0].as_ref().unwrap().latest().is_none());
        app.change_settings(&Edit::Reset { key: Key::VrHeadsetTracking }).unwrap();
        look(&app, &seen);
        assert!(app.headset.lock().tracking());
    }

    #[test]
    fn the_headset_sends_nothing_while_a_webcam_is_about_to() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        until_tracking(&app, &seen);
        make_way(&app);
        assert!(claims(&app) && !app.headset.lock().tracking(), "it asks for the port and does not use it");
        assert!(app.headset.lock().priority.is_none());
        std::thread::sleep(Duration::from_millis(50));
        let sent = || app.tracker.lock().receivers[0].as_ref().unwrap().state().packets;
        let before = sent();
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(sent(), before);
    }

    #[test]
    fn headstart_goes_ahead_of_the_game_only_while_the_headset_is_the_tracker() {
        use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetPriorityClass, HIGH_PRIORITY_CLASS};
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        let held = || app.headset.lock().priority.is_some();
        look(&app, &seen);
        until_shown(&app);
        assert!(!held(), "the game is on the screen, and the port is still listened to");
        until_tracking(&app, &seen);
        assert!(held());
        assert_eq!(unsafe { GetPriorityClass(GetCurrentProcess()) }, HIGH_PRIORITY_CLASS);
        look(&app, &seen);
        assert!(held());
        set(&app, Setting::VrHeadsetTracking(false));
        look(&app, &seen);
        assert!(!held(), "the headset only shows the game");
        app.change_settings(&Edit::Reset { key: Key::VrHeadsetTracking }).unwrap();
        until_tracking(&app, &seen);
        assert!(held());
        end(&app);
        assert!(!held());
    }

    #[test]
    fn a_new_tracker_port_and_exit_each_leave_steamvr() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        let port_of = |app: &App| match app.headset.lock().running.as_ref().unwrap().way() {
            Way::Screen(target) => target.port(),
            Way::Inside => panic!("SteamVR was wanted"),
        };
        let first = port_of(&app);
        let port = free_ports();
        app.reopen(|t| t.port = port);
        until_shown_again(&app, &seen);
        assert_eq!((first == port, port_of(&app)), (false, port));
        assert!(joined(&seen));
        end(&app);
        assert!(!joined(&seen));
        step_with(&app, |_| panic!("joined SteamVR again on the way out"));
        go_on(&app);
        look(&app, &seen);
        until_shown(&app);
    }

    #[test]
    fn vr_turned_off_and_on_between_two_looks_has_the_headset_start_over() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        set(&app, Setting::VrMode(Mode::Screen));
        look(&app, &seen);
        assert!(app.headset.lock().running.is_some(), "another change leaves it running");
        set(&app, Setting::VrEnabled(false));
        set(&app, Setting::VrEnabled(true));
        look(&app, &seen);
        assert!(app.headset.lock().running.is_none(), "the one before is told to stop, and none starts beside it");
        until_shown_again(&app, &seen);
        look(&app, &seen);
        assert!(app.headset.lock().shows_a_game(), "and it stays up");
    }

    #[test]
    fn a_steamvr_that_does_not_answer_holds_up_no_look_and_none_starts_beside_it() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        seen.hang();
        let soon = |what: &str, act: &dyn Fn()| {
            let asked = Instant::now();
            act();
            assert!(asked.elapsed() < Duration::from_secs(1), "{what} took {:?}", asked.elapsed());
        };
        let beside = |app: &App| step_with(app, |_| panic!("started beside the one that has not ended"));
        set(&app, Setting::VrEnabled(false));
        soon("turning VR off", &|| look(&app, &seen));
        assert!(joined(&seen) && !app.headset.lock().tracking() && !claims(&app));
        set(&app, Setting::VrEnabled(true));
        soon("turning VR on again", &|| beside(&app));
        assert_eq!(app.headset.lock().failed, None, "it has not had long to end yet");
        app.headset.lock().ending.as_mut().unwrap().1 -= LATE;
        beside(&app);
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::NotAnswering));
        seen.answer_again();
        until_shown_again(&app, &seen);
        assert_eq!(app.headset.lock().failed, None);
    }

    #[test]
    fn headstart_exits_within_two_seconds_or_so_of_a_steamvr_that_does_not_answer() {
        for off_first in [false, true] {
            let app = playing();
            let seen = Arc::new(Steamvr::default());
            look(&app, &seen);
            until_shown(&app);
            seen.hang();
            if off_first {
                set(&app, Setting::VrEnabled(false));
                look(&app, &seen);
            }
            let asked = Instant::now();
            end(&app);
            let took = asked.elapsed();
            assert!(took >= EXIT_WAIT && took < EXIT_WAIT + Duration::from_secs(1), "{took:?}");
            // The update it was to exit for did not go in.
            go_on(&app);
            set(&app, Setting::VrEnabled(true));
            step_with(&app, |_| panic!("started beside the one that has not ended"));
            seen.answer_again();
            until_shown_again(&app, &seen);
        }
    }

    #[test]
    fn an_update_that_waits_for_a_game_leaves_the_game_on_the_screen() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        let _held_off = crate::relays::hold_off_loads();
        look(&app, &seen);
        assert!(app.headset.lock().shows_a_game());
    }

    /// Steps `turn` once a second for `seconds` from `from`, and says when it sends, in seconds.
    fn run(turn: &mut Turn, from: Instant, seconds: u64, seen: impl Fn(Instant) -> Seen) -> Vec<u64> {
        let mut sends = Vec::new();
        for s in 0..seconds {
            let now = from + Duration::from_secs(s);
            turn.step(now, seen(now));
            if turn.sending.is_some() {
                sends.push(s);
            }
        }
        sends
    }

    const ALONE: Seen = Seen { claims: true, receiver: Some(1), webcam: None, other_heard: None };

    fn secs(t: Instant, s: f64) -> Instant {
        t + Duration::from_secs_f64(s)
    }

    #[test]
    fn a_headset_alone_sends_once_the_port_has_been_listened_to() {
        let t0 = Instant::now();
        assert_eq!(run(&mut Turn::default(), t0, 5, |_| ALONE), [1, 2, 3, 4]);
        let mut open_already = Turn::default();
        run(&mut open_already, t0, 5, |_| Seen { claims: false, ..ALONE });
        assert_eq!(run(&mut open_already, secs(t0, 5.0), 2, |_| ALONE), [0, 1], "listened to before the game was on the screen");
        run(&mut open_already, secs(t0, 7.0), 1, |_| Seen { claims: false, ..ALONE });
        assert_eq!(run(&mut open_already, secs(t0, 8.0), 3, |_| Seen { receiver: Some(2), ..ALONE }), [1, 2], "opened again between two looks");
    }

    /// OpenTrack's SteamVR input running already is the usual one.
    #[test]
    fn a_tracker_already_sending_has_the_headset_send_nothing_until_it_is_ten_seconds_quiet() {
        let t0 = Instant::now();
        let mut turn = Turn::default();
        assert!(run(&mut turn, t0, 30, |now| Seen { other_heard: Some(now), ..ALONE }).is_empty());
        assert!(turn.other);
        let last = Some(secs(t0, 29.5));
        assert_eq!(run(&mut turn, secs(t0, 30.0), 12, |_| Seen { other_heard: last, ..ALONE }), [10, 11]);
        assert!(!turn.other);
    }

    #[test]
    fn a_tracker_that_starts_later_takes_the_head_and_the_headset_has_it_back_ten_seconds_after() {
        let t0 = Instant::now();
        let mut turn = Turn::default();
        // Sends from 5.5 s to 20 s.
        let phone = |now: Instant| Seen { other_heard: (now >= secs(t0, 5.5)).then(|| now.min(secs(t0, 20.0))), ..ALONE };
        assert_eq!(run(&mut turn, t0, 32, phone), [1, 2, 3, 4, 5, 30, 31]);
    }

    /// The receiver of a port opened again has forgotten who sent.
    #[test]
    fn a_port_opened_again_does_not_end_the_wait_for_the_other_tracker() {
        let t0 = Instant::now();
        for sent_before in [true, false] {
            let mut turn = Turn::default();
            run(&mut turn, t0, 3, |now| Seen { other_heard: (!sent_before).then_some(now), ..ALONE });
            assert_eq!(turn.sending.is_some(), sent_before);
            assert!(run(&mut turn, secs(t0, 3.0), 1, |now| Seen { other_heard: Some(now), ..ALONE }).is_empty());
            run(&mut turn, secs(t0, 4.0), 1, |_| Seen { claims: false, receiver: None, ..ALONE });
            assert!(!turn.other, "nothing is on the screen");
            assert_eq!(run(&mut turn, secs(t0, 5.0), 10, |_| Seen { receiver: Some(2), ..ALONE }), [8, 9], "{sent_before}");
        }
    }

    #[test]
    fn the_headset_waits_for_a_webcam_that_feeds_player_one() {
        let t0 = Instant::now();
        let mut turn = Turn::default();
        let webcam = |player| move |_| Seen { webcam: Some(player), ..ALONE };
        assert_eq!(run(&mut turn, t0, 3, webcam(2)), [1, 2]);
        assert!(run(&mut turn, secs(t0, 3.0), 3, webcam(1)).is_empty());
        assert!(!turn.other, "a webcam is no other tracker");
        assert_eq!(run(&mut turn, secs(t0, 6.0), 2, |_| ALONE), [0, 1], "at once after it");
        assert!(run(&mut turn, secs(t0, 8.0), 2, |_| Seen { claims: false, ..ALONE }).is_empty());
    }

    #[test]
    fn another_tracker_s_packets_have_the_headset_send_nothing_and_the_settings_say_so() {
        let app = playing();
        set(&app, Setting::TrackerSmoothingPlayer { player: 1, on: true });
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        until_tracking(&app, &seen);
        look(&app, &seen);
        assert!(app.headset.lock().tracking(), "its own packets are not another tracker's");

        let port = app.tracker.lock().port;
        let opentrack = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
        let from = opentrack.local_addr().unwrap().to_string();
        until("the headset gives way", || {
            opentrack.send_to(&[0; 48], ("127.0.0.1", port)).unwrap();
            look(&app, &seen);
            !app.headset.lock().tracking()
        });
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::Showing { pid: GAME, other_tracker: true }));
        assert_eq!(app.backend_smoothing().unwrap().players, [1], "the games smooth that tracker");
        assert!(claims(&app), "the webcam waits too");
        std::thread::sleep(Duration::from_millis(50));
        opentrack.send_to(&[0; 48], ("127.0.0.1", port)).unwrap();
        let state = || app.tracker.lock().receivers[0].as_ref().unwrap().state();
        until("its packet arrives", || state().source.as_deref() == Some(from.as_str()));
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(state().source.as_deref(), Some(from.as_str()), "nothing from the headset");

        // Turned off and on again within the ten seconds.
        set(&app, Setting::VrEnabled(false));
        look(&app, &seen);
        set(&app, Setting::VrEnabled(true));
        until_shown_again(&app, &seen);
        std::thread::sleep(LISTEN);
        look(&app, &seen);
        assert!(!app.headset.lock().tracking() && app.headset.lock().turn.other);
    }

    #[test]
    fn a_headset_turned_off_and_on_again_does_not_wait_for_its_own_last_packets() {
        let app = playing();
        let seen = Arc::new(Steamvr::default());
        look(&app, &seen);
        until_shown(&app);
        until_tracking(&app, &seen);
        std::thread::sleep(Duration::from_millis(50));
        set(&app, Setting::VrEnabled(false));
        look(&app, &seen);
        set(&app, Setting::VrEnabled(true));
        until_shown_again(&app, &seen);
        std::thread::sleep(LISTEN);
        look(&app, &seen);
        assert!(app.headset.lock().tracking());
    }

    #[test]
    fn with_no_game_on_the_settings_say_whether_steamvr_is_there() {
        let dir = std::env::temp_dir().join(format!("headstart-headset-registry-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        assert_eq!(before_a_game(&dir.join("missing.vrpath")), Ok(HeadsetView::NotInstalled));
        let broken = dir.join("broken.vrpath");
        std::fs::write(&broken, "{").unwrap();
        assert!(matches!(before_a_game(&broken), Ok(HeadsetView::Failed { reason }) if reason.contains("broken.vrpath")));
        let kinds = [HeadsetView::NotRunning, HeadsetView::Showing { pid: 5, other_tracker: true }, HeadsetView::Failed { reason: "why".into() }, HeadsetView::of(Screen::OtherVersion("version 2".into()), false), HeadsetView::NotAnswering].map(|v| serde_json::to_string(&v).unwrap());
        assert_eq!(kinds, [r#"{"kind":"not_running"}"#, r#"{"kind":"showing","pid":5,"other_tracker":true}"#, r#"{"kind":"failed","reason":"why"}"#, r#"{"kind":"other_version"}"#, r#"{"kind":"not_answering"}"#]);
    }

    /// VR on with the player inside the game, and the game `pid` on.
    fn playing_inside(pid: u32) -> App {
        let app = auto_app();
        set(&app, Setting::VrMode(Mode::Inside));
        set(&app, Setting::VrEnabled(true));
        turn_on_game(&app, pid);
        app
    }

    /// One look at an OpenXR runtime with its headset, which starts at most once.
    fn look_inside(app: &App, headset: &Runtime) {
        step_with(app, |w| {
            assert_eq!(w.way, Way::Inside);
            Vr::start(headset.entry(), w.games.clone(), Box::new(|_| {})).map(Holder::Inside).map_err(|e| e.to_string())
        });
    }

    #[test]
    fn a_game_is_told_to_draw_as_large_as_the_settings_say_and_takes_a_change_as_it_runs() {
        let process = Process::new();
        let (app, headset) = (playing_inside(process.id()), Runtime::default());
        headset.script(|s| (s.size, s.looks) = ((1000, 1000), false));
        set(&app, Setting::VrResolution(80));
        set(&app, Setting::VrAutomaticResolution(false));
        let mut game = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        game.show(0, None);
        headset.run_free();
        until("the game is told", || {
            look_inside(&app, &headset);
            game.view().is_some_and(|v| v.size == (800, 800))
        });
        set(&app, Setting::VrResolution(60));
        until("the change is told", || {
            look_inside(&app, &headset);
            game.view().is_some_and(|v| v.size == (600, 600))
        });
        end(&app);
    }

    #[test]
    fn a_game_is_told_how_far_the_aim_goes_and_takes_a_change_as_it_runs() {
        let process = Process::new();
        let (app, headset) = (playing_inside(process.id()), Runtime::default());
        headset.script(|s| s.looks = false);
        set(&app, Setting::VrTurnAt(20));
        let mut game = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        game.show(0, None);
        headset.run_free();
        for degrees in [20, 0] {
            set(&app, Setting::VrTurnAt(degrees));
            until("the game is told", || {
                look_inside(&app, &headset);
                game.view().is_some_and(|v| v.turn_at == (degrees as f32).to_radians())
            });
        }
        end(&app);
    }

    #[test]
    fn a_game_is_told_how_high_the_player_looks_from_unless_they_sit_in_it() {
        let process = Process::new();
        let (app, headset) = (playing_inside(process.id()), Runtime::default());
        headset.script(|s| s.looks = false);
        set(&app, Setting::VrHeight(20));
        let mut game = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        game.show(0, None);
        headset.run_free();
        for (cm, seated, told) in [(20, false, 200), (5, false, 50), (5, true, 0)] {
            set(&app, Setting::VrHeight(cm));
            app.relays.lock().get_mut(&process.id()).unwrap().seated = seated;
            until("the game is told", || {
                look_inside(&app, &headset);
                game.view().is_some_and(|v| v.raise == told)
            });
        }
        end(&app);
    }

    #[test]
    fn automatic_is_not_for_a_game_that_is_to_keep_the_headsets_size() {
        let app = playing_inside(GAME);
        turn_on_game(&app, GAME + 1);
        assert!(wanted(&app).unwrap().full_size.is_empty());
        app.relays.lock().get_mut(&GAME).unwrap().vr_full_size = true;
        let wanted = wanted(&app).unwrap();
        assert_eq!((wanted.resolution, wanted.full_size), (Resolution::Automatic, vec![GAME]));
    }

    #[test]
    fn a_game_left_out_of_the_list_for_a_moment_is_not_told_of_again() {
        let process = Process::new();
        let pid = process.id();
        let (app, headset) = (playing_inside(pid), Runtime::default());
        let _game = Game::new(pid, software_card(), (6, 4), (8, 3));
        app.headset.lock().no_picture = crate::no_picture::NoPicture::of(pid, "No picture");
        headset.run_free();
        look_inside(&app, &headset);
        look_inside(&app, &headset);
        until("the player is told", || says(&app) == HeadsetView::NoPicture { pid });
        // As it is once the message has been read.
        app.headset.lock().told.done(pid);
        until("the headset is the player's again", || says(&app) == HeadsetView::Waiting);

        let relays = std::mem::take(&mut *app.relays.lock());
        until("the headset is let go of", || {
            step_with(&app, |_| panic!("nothing is on"));
            let slot = app.headset.lock();
            slot.running.is_none() && slot.ending.is_none()
        });
        *app.relays.lock() = relays;
        let before = headset.calls().len();
        look_inside(&app, &headset);
        look_inside(&app, &headset);
        std::thread::sleep(Duration::from_millis(600));
        assert_eq!((says(&app), headset.calls().len()), (HeadsetView::Waiting, before));

        // Another process under its number has not been told of.
        app.headset.lock().no_picture = Default::default();
        look_inside(&app, &headset);
        app.headset.lock().no_picture = crate::no_picture::NoPicture::of(pid, "No picture");
        look_inside(&app, &headset);
        until("the player is told", || says(&app) == HeadsetView::NoPicture { pid });
    }

    fn says(app: &App) -> HeadsetView {
        view(app, || panic!("looked for SteamVR")).unwrap()
    }

    /// The game `pid`, with a picture that nobody can be inside of, and the runtime that is asked for
    /// a headset once it has one.
    struct Vision {
        app: App,
        headset: Runtime,
        game: Game,
        pid: u32,
        _process: Process,
    }

    impl Vision {
        fn new() -> Vision {
            let process = Process::new();
            let pid = process.id();
            let mut v = Vision { app: playing_inside(pid), headset: Runtime::default(), game: Game::new(pid, software_card(), (6, 4), (8, 3)), pid, _process: process };
            look_inside(&v.app, &v.headset);
            assert_eq!(says(&v.app), HeadsetView::Waiting);
            assert!(v.headset.calls().is_empty(), "the game has no picture yet");
            v.show_to_nobody_inside();
            v
        }

        /// As a game does whose view goes by a head tracker.
        fn show_to_nobody_inside(&mut self) {
            let slot = self.game.free();
            let handle = self.game.handle(slot);
            self.game.say(1, handle, None, 0);
            self.headset.frame();
        }

        fn show(&mut self, drawn: Option<Drawn>) -> headstart_headset::vr::share::View {
            let slot = self.game.free();
            self.game.show(slot, drawn);
            self.headset.frame();
            self.game.view().unwrap()
        }

        fn inside(&mut self) {
            let id = self.game.view().unwrap().id;
            self.show(Some(Drawn { id, fov: FOV, hud: None }));
            assert_eq!(says(&self.app), HeadsetView::Inside { pid: self.pid });
        }

        fn claimed(&self) -> bool {
            let now = Instant::now();
            claimed_at(&self.app, now) == Some(now)
        }

        /// What Auto webcam's looks in the half minute from `from` come to.
        fn webcam_does(&self, from: Instant) -> Option<webcam::Act> {
            let mut auto = webcam::Auto::default();
            (0..30).map(|s| secs(from, f64::from(s))).map(|now| auto.step(now, webcam::look(&self.app, now).unwrap().seen)).find(|act| *act != webcam::Act::Nothing)
        }
    }

    #[test]
    fn a_player_inside_a_game_needs_no_tracker_and_one_in_front_of_its_screen_does() {
        let mut v = Vision::new();
        assert_eq!((says(&v.app), v.claimed()), (HeadsetView::OnScreen { pid: v.pid }, false), "its view goes by a head tracker");
        assert_eq!(v.webcam_does(Instant::now()), Some(webcam::Act::Start));
        assert!(v.show(None).up);
        assert_eq!((says(&v.app), v.claimed()), (HeadsetView::OnScreen { pid: v.pid }, true), "the menu of a game the player gets inside of");
        v.inside();
        assert!(v.claimed());
        look_inside(&v.app, &v.headset);
        {
            let slot = v.app.headset.lock();
            assert!(slot.shows_a_game() && slot.priority.is_some());
            assert!(!slot.tracking(), "no pose goes to the tracker port");
        }
        // Being inside failed in the game, and its picture for a screen goes on.
        v.show_to_nobody_inside();
        assert_eq!((says(&v.app), v.claimed()), (HeadsetView::OnScreen { pid: v.pid }, false));

        set(&v.app, Setting::VrEnabled(false));
        assert_eq!(says(&v.app), HeadsetView::Off);
        v.headset.run_free();
        until("the runtime is left", || {
            look_inside(&v.app, &v.headset);
            v.app.headset.lock().ending.is_none()
        });
        v.headset.assert_left();
        assert!(!v.game.view().unwrap().up && v.app.headset.lock().priority.is_none());
    }

    #[test]
    fn a_game_that_loads_for_half_a_minute_keeps_the_player_inside_and_the_webcam_off() {
        let mut v = Vision::new();
        v.inside();
        v.headset.pass(60_000_000_000);
        v.headset.frame();
        look_inside(&v.app, &v.headset);
        assert_eq!(says(&v.app), HeadsetView::Inside { pid: v.pid });
        assert_eq!(v.webcam_does(Instant::now()), None);

        // Its window is away for a while.
        follow_relays(&v.app, &KeptAtListing::of(&v.app), &mut []);
        for _ in 0..3 {
            step_with(&v.app, |_| panic!("the one that shows the game was stopped"));
            v.headset.frame();
            assert!(v.app.headset.lock().shows_a_game());
        }
        turn_on_game(&v.app, v.pid);
        look_inside(&v.app, &v.headset);
        v.game.show_none();
        v.headset.frame();
        assert!(!v.app.headset.lock().shows_a_game());
        // From after the last of the looks above, which were ahead of the clock.
        assert_eq!(v.webcam_does(secs(Instant::now(), 30.0)), Some(webcam::Act::Start));
        v.app.relays.lock().clear();
        v.headset.run_free();
        until("the runtime is left", || {
            step_with(&v.app, |_| panic!("no game is on"));
            v.app.headset.lock().ending.is_none()
        });
    }

    #[test]
    fn another_game_receives_the_same_headset_pose() {
        let mut v = Vision::new();
        v.inside();
        let at_the_centre = v.game.view().unwrap().head;
        let mut head = at_the_centre;
        head.position.x += 0.5;
        v.headset.head(head);
        v.headset.frame();
        assert_ne!(v.game.view().unwrap().head, at_the_centre);

        // A process of its own: other tests' headsets tell GAME where the head is at the same time.
        let process = Process::new();
        turn_on_game(&v.app, process.id());
        look_inside(&v.app, &v.headset);
        v.headset.frame();
        let mut other = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        assert_eq!(other.view(), v.game.view(), "both are told where the head is");
        v.headset.run_free();
    }

    #[test]
    fn another_way_into_the_headset_starts_once_the_one_before_has_been_left() {
        let (app, seen, headset) = (playing(), Arc::new(Steamvr::default()), Runtime::default());
        let process = Process::new();
        turn_on_game(&app, process.id());
        let mut game = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        game.show(0, None);
        look(&app, &seen);
        until_shown(&app);
        headset.run_free();
        set(&app, Setting::VrMode(Mode::Inside));
        until("the player's headset is looked for through OpenXR", || {
            step_with(&app, |w| {
                assert!(!joined(&seen), "SteamVR was still joined");
                Vr::start(headset.entry(), w.games.clone(), Box::new(|_| {})).map(Holder::Inside).map_err(|e| e.to_string())
            });
            says(&app) == HeadsetView::OnScreen { pid: process.id() }
        });
        set(&app, Setting::VrMode(Mode::Screen));
        until("the game is on SteamVR's screen again", || {
            if app.headset.lock().ending.is_none() && app.headset.lock().running.as_ref().is_some_and(|h| h.way() == Way::Inside) {
                headset.assert_right();
            }
            look(&app, &seen);
            app.headset.lock().shows_a_game()
        });
        headset.assert_left();
        end(&app);
    }

    #[test]
    fn an_openxr_runtime_that_does_not_answer_holds_up_no_look_and_none_starts_beside_it() {
        let (process, headset) = (Process::new(), Runtime::default());
        let app = playing_inside(process.id());
        let mut game = Game::new(process.id(), software_card(), (6, 4), (8, 3));
        game.show(0, None);
        headset.run_free();
        look_inside(&app, &headset);
        until("the game is in the headset", || says(&app) == HeadsetView::OnScreen { pid: process.id() });
        headset.script(|s| s.hangs = true);
        std::thread::sleep(Duration::from_millis(100));
        set(&app, Setting::VrEnabled(false));
        look_inside(&app, &headset);
        set(&app, Setting::VrEnabled(true));
        let beside = |app: &App| step_with(app, |_| panic!("started beside the one that has not ended"));
        beside(&app);
        assert_eq!(app.headset.lock().failed, None, "it has not had long to end yet");
        app.headset.lock().ending.as_mut().unwrap().1 -= LATE;
        beside(&app);
        assert_eq!(says(&app), HeadsetView::RuntimeNotAnswering);
        headset.script(|s| s.hangs = false);
        until("it is looked for again", || {
            look_inside(&app, &headset);
            says(&app) == HeadsetView::OnScreen { pid: process.id() }
        });
        headset.run_free();
        end(&app);
        headset.assert_left();
    }

    #[test]
    fn a_runtime_is_not_asked_for_a_headset_before_a_game_is_on() {
        let app = auto_app();
        set(&app, Setting::VrMode(Mode::Inside));
        set(&app, Setting::VrEnabled(true));
        step_with(&app, |w| panic!("looked for a headset: {w:?}"));
        assert_eq!(says(&app), HeadsetView::Waiting);
    }

    #[test]
    fn the_settings_are_told_each_thing_that_can_be_said_of_openxr() {
        let kinds = [
            (Inside::Starting, r#"{"kind":"looking"}"#),
            (Inside::NoRuntime, r#"{"kind":"no_runtime"}"#),
            (Inside::NoHeadset, r#"{"kind":"no_headset"}"#),
            (Inside::Resting, r#"{"kind":"resting"}"#),
            (Inside::Unseen, r#"{"kind":"unseen"}"#),
            (Inside::Waiting, r#"{"kind":"waiting"}"#),
            (Inside::Untracked, r#"{"kind":"untracked"}"#),
            (Inside::Inside(5), r#"{"kind":"inside","pid":5}"#),
            (Inside::Flat(5), r#"{"kind":"on_screen","pid":5}"#),
            (Inside::OnScreen(5), r#"{"kind":"on_screen","pid":5}"#),
            (Inside::NoPicture(5), r#"{"kind":"no_picture","pid":5}"#),
            (Inside::NotAnswering, r#"{"kind":"runtime_not_answering"}"#),
            (Inside::Closed, r#"{"kind":"closed"}"#),
            (Inside::Lost("why".into()), r#"{"kind":"lost","reason":"why"}"#),
            (Inside::OtherVersion("version 3".into()), r#"{"kind":"other_version"}"#),
            (Inside::Failed("why".into()), r#"{"kind":"failed","reason":"why"}"#),
        ];
        for (state, said) in kinds {
            assert_eq!(serde_json::to_string(&HeadsetView::of_inside(state)).unwrap(), said);
        }
    }
}
