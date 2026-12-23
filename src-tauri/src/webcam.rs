// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The built-in webcam tracker. It sends OpenTrack UDP to Headstart's own tracker port on
//! 127.0.0.1, so its poses reach the head view, every enabled game and mouse look the
//! same way a phone's or OpenTrack's do.

use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4};
use std::sync::{Arc, LazyLock};
use std::time::{Duration, Instant};

use headshot::give_way::{self, GiveWay};
use headshot::response::{AxisResponse, Response};
use headshot_ort::Files;
use headstart_core::locale::Msg;
use headstart_core::msg;
use headstart_webcam::camera::{self, CameraInfo, MfThread};
use headstart_webcam::log::Log;
use headstart_webcam::response::{Axes, Axis};
use headstart_webcam::session::{Failure, Poses, Preview, Problem, Session, SessionState, Tuning};
use serde::Serialize;
use tauri::{AppHandle, Manager, State};
#[cfg(windows)]
use windows_sys::Win32::System::Threading::{GetCurrentProcess, SetPriorityClass, HIGH_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, PROCESS_CREATION_FLAGS};

use crate::settings::{self, WebcamValues};
#[cfg(target_os = "linux")]
use crate::share::idle;
use crate::share::ShareView;
use crate::tracker::Tracker;
use crate::{webcam_pack, App};

pub struct Running {
    session: Session,
    camera: String,
    started: Instant,
    /// Set when the poses go to a port of the user's choosing, which may still be one of Headstart's.
    send_port: Option<u16>,
}

/// Headstart runs at high priority class while a webcam session's thread runs, so the
/// tracker's threads go ahead of a game that fills every core; MMCSS does not suit work
/// this heavy. Only then, so the app's polling does not go ahead of the game the rest of
/// the time. Processes Headstart starts get normal class either way.
struct HighPriority;

#[cfg(windows)]
impl HighPriority {
    fn take() -> HighPriority {
        set_priority_class(HIGH_PRIORITY_CLASS, "raising HeadStart to high priority class for the webcam");
        HighPriority
    }
}

#[cfg(windows)]
impl Drop for HighPriority {
    fn drop(&mut self) {
        set_priority_class(NORMAL_PRIORITY_CLASS, "putting HeadStart back to normal priority class after the webcam");
    }
}

/// Linux has no priority class; the session's threads ask for their own nice value
/// (headstart_webcam::priority).
#[cfg(not(windows))]
impl HighPriority {
    fn take() -> HighPriority {
        HighPriority
    }
}

#[cfg(windows)]
fn set_priority_class(class: PROCESS_CREATION_FLAGS, what: &str) {
    if unsafe { SetPriorityClass(GetCurrentProcess(), class) } == 0 {
        panic!("{what}: {}", std::io::Error::last_os_error());
    }
}

impl Running {
    pub fn running(&self) -> bool {
        self.session.running()
    }

    /// The player whose port among Headstart's own the poses go to, or None for another app's port.
    pub fn player(&self, tracker_port: u16) -> Option<u8> {
        player_for(self.send_port, tracker_port)
    }

    pub fn send_port(&self) -> Option<u16> {
        self.send_port
    }

    /// Running, with its poses going into one of Headstart's own tracker ports.
    pub fn feeds_headstart(&self, tracker_port: u16) -> bool {
        self.running() && self.player(tracker_port).is_some()
    }

    /// Makes the next tracked frame the webcam's centre (the recenter key).
    pub fn recenter(&self) {
        self.session.recenter();
    }

    /// The session has a centre.
    pub fn centred(&self) -> bool {
        self.session.centred()
    }

    /// Where the session's poses come from, once its sender is open.
    fn source(&self) -> Option<SocketAddr> {
        self.session.source()
    }
}

/// How long the tracker port must have heard nothing but the webcam before Auto webcam
/// starts it.
const QUIET: Duration = Duration::from_secs(3);
/// How long Auto webcam waits after finding no camera, or after its webcam stopped by itself.
const RETRY: Duration = Duration::from_secs(30);

/// What Auto webcam sees of the webcam and the tracker port, one look.
#[derive(Debug, Clone, Copy)]
pub struct Seen {
    /// Auto webcam is on (`[webcam] auto_start`), the tracker is not
    /// stopped and the webcam sends to player one's port.
    pub auto: bool,
    /// A game Headstart turned on is running.
    pub games: bool,
    /// Player one's tracker port is open.
    pub port_open: bool,
    /// When the running webcam session started, None while none runs.
    pub running_since: Option<Instant>,
    /// When the watched port, open since it last opened, last heard a sender other than the
    /// running webcam session. None while the session sends to another app's port, and before
    /// its sender is open.
    pub other_heard: Option<Instant>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Act {
    Nothing,
    Start,
    Stop,
    /// Stop the webcam for another tracker sending into its port.
    GiveWay,
    /// Start the webcam the user had started again: the tracker it gave way to went quiet.
    Resume,
}

/// Auto webcam's part in the webcam: with a game on and no other tracker sending, the webcam
/// runs. Another tracker that starts sending into the port a webcam feeds stops that webcam,
/// however it was started, or the games would get both trackers' packets in turn, and once
/// that tracker has gone quiet the webcam comes back (headshot-runtime's `give_way` rule). One
/// stopped by hand stays stopped until no game is on.
#[derive(Debug, Default)]
pub struct Auto {
    started: bool,
    declined: bool,
    way: GiveWay,
    /// The webcam that gave way was started by hand, so it comes back by itself.
    back_by_hand: bool,
    /// The note stays when the last game closes: it says what became of a webcam that gave way.
    note_outlasts_games: bool,
    /// The running webcam is one that came back, which its note says while it runs.
    resumed: bool,
    quiet_since: Option<Instant>,
    hold_until: Option<Instant>,
    note: Option<Msg>,
}

/// The process's clock in nanoseconds, as headshot-runtime's rules take it. Signed, so an
/// instant from before the first look still reads as earlier.
pub(crate) fn ns(at: Instant) -> i64 {
    static ZERO: LazyLock<Instant> = LazyLock::new(Instant::now);
    match at.checked_duration_since(*ZERO) {
        Some(d) => d.as_nanos() as i64,
        None => -(ZERO.duration_since(at).as_nanos() as i64),
    }
}

impl Auto {
    pub fn step(&mut self, now: Instant, seen: Seen) -> Act {
        let running = seen.running_since.is_some();
        let heard = seen.other_heard.map(ns);
        if self.resumed && !running {
            self.resumed = false;
            self.note_outlasts_games = false;
            self.note = None;
        }
        if !seen.games {
            self.declined = false;
            if !self.started && !self.note_outlasts_games {
                self.note = None;
            }
        }
        match self.way.step(ns(now), seen.running_since.map(ns), heard) {
            give_way::Act::Stop => {
                self.back_by_hand = !self.started;
                self.started = false;
                self.quiet_since = None;
                self.note = Some(msg!("webcam.auto.gave_way"));
                self.note_outlasts_games = true;
                return Act::GiveWay;
            }
            // One Auto webcam started comes back as Auto webcam starts one, if a game still wants
            // it. Only a port the user stopped is closed while the webcam waits (`waiting`).
            give_way::Act::Resume => {
                if std::mem::take(&mut self.back_by_hand) && seen.port_open {
                    return Act::Resume;
                }
            }
            give_way::Act::Nothing => {}
        }
        let wanted = seen.auto && seen.games && !self.declined;
        if self.started {
            if !running {
                self.started = false;
                self.hold_until = Some(now + RETRY);
                self.note = None;
                return Act::Nothing;
            }
            if !wanted {
                self.started = false;
                self.note = None;
                return Act::Stop;
            }
            return Act::Nothing;
        }
        if running || !wanted || !seen.port_open {
            self.quiet_since = None;
            return Act::Nothing;
        }
        if self.hold_until.is_some_and(|t| now < t) {
            return Act::Nothing;
        }
        let open_since = *self.quiet_since.get_or_insert(now);
        // The rule keeps the other tracker's last packet past a port opened again, which the
        // receiver forgets, so a webcam that gave way waits for it.
        if now.duration_since(open_since) < QUIET || self.way.gave_way() || give_way::other_sending_lately(ns(now), heard) {
            return Act::Nothing;
        }
        Act::Start
    }

    /// A webcam gave way and waits for the other tracker to go quiet, which only an open port
    /// can hear.
    pub fn waiting(&self) -> bool {
        self.way.gave_way()
    }

    fn started(&mut self) {
        self.started = true;
        self.way.forget();
        self.back_by_hand = false;
        self.note_outlasts_games = false;
        self.resumed = false;
        self.quiet_since = None;
        self.note = Some(msg!("webcam.auto.started"));
    }

    fn resumed(&mut self) {
        self.started = false;
        self.resumed = true;
        self.note = Some(msg!("webcam.auto.resumed"));
    }

    fn gave_way_to_headset(&mut self) {
        self.note = Some(msg!("webcam.auto.gave_way_headset"));
    }

    fn not_resumed(&mut self, note: Msg) {
        self.note = Some(note);
    }

    fn hold(&mut self, now: Instant) {
        self.quiet_since = None;
        self.hold_until = Some(now + RETRY);
    }

    fn started_by_hand(&mut self) {
        self.started = false;
        self.declined = false;
        self.way.forget();
        self.back_by_hand = false;
        self.note_outlasts_games = false;
        self.resumed = false;
        self.note = None;
    }

    fn stopped_by_hand(&mut self) {
        self.started = false;
        self.declined = true;
        self.way.forget();
        self.back_by_hand = false;
        self.note_outlasts_games = false;
        self.resumed = false;
        self.note = None;
    }
}

/// The camera Auto webcam starts: the one the user chose while it is plugged in, or the first
/// camera when none was chosen, as the Tracker page offers it.
/// Media Foundation is started and shut down on a thread of its own, so a failure there ends
/// that thread and not the auto thread that asked.
pub fn auto_camera(saved: Option<String>) -> Result<Option<String>, String> {
    let cameras = std::thread::spawn(|| {
        let _mf = MfThread::init().map_err(|e| e.to_string())?;
        camera::list().map_err(|e| e.to_string())
    })
    .join()
    .map_err(|e| format!("listing the cameras panicked: {}", e.downcast_ref::<String>().map(String::as_str).or_else(|| e.downcast_ref::<&str>().copied()).unwrap_or("no message")))??;
    Ok(match saved {
        Some(id) => cameras.into_iter().find(|c| c.id == id).map(|c| c.id),
        None => cameras.into_iter().next().map(|c| c.id),
    })
}

/// The player whose port Auto webcam listens to for other trackers: the port a running session
/// sends into, once its sender is open, as its packets are only told from another tracker's by
/// that address; player one's while none runs; none for a session sending to another app.
fn watched_player(running: bool, own: Option<SocketAddr>, sent: Option<u16>, tracker_port: u16) -> Option<u8> {
    match (running, own) {
        (false, _) => Some(1),
        (true, Some(_)) => player_for(sent, tracker_port),
        (true, None) => None,
    }
}

/// When the port of `player` last heard a sender that is not one of `ours`.
pub(crate) fn other_heard(tracker: &Tracker, player: Option<u8>, ours: impl Fn(SocketAddr, Instant) -> bool) -> Option<Instant> {
    player.and_then(|p| tracker.receivers[usize::from(p) - 1].as_ref()).and_then(|r| r.last_heard_except(ours))
}

/// Whether the headset, which tracks player one alone, takes over from a webcam that sends to
/// the player `watched`.
fn headset_takes(claimed: bool, watched: Option<u8>) -> bool {
    claimed && watched == Some(1)
}

/// Whether it is the headset a webcam stops for. The headset gives way itself to another tracker,
/// last heard at `outside`, and then the webcam stops for that one.
fn stops_for_headset(headset: bool, now: Instant, outside: Option<Instant>) -> bool {
    headset && !give_way::other_sending_lately(ns(now), outside.map(ns))
}

/// Has HeadStart Camera there, black, while it is shared and no webcam runs: from the auto thread.
#[cfg(target_os = "linux")]
pub fn share_step(app: &AppHandle) {
    // No session starts or ends meanwhile.
    let _one = STARTING.lock();
    let state = app.state::<App>();
    let Ok(wanted) = state.settings_with(|f| f.webcam().share) else { return };
    let session = state.webcam.lock().as_ref().filter(|r| r.running()).map(|r| r.session.state());
    match session {
        None if wanted => idle::start(),
        None => idle::stop(),
        Some(s) if wanted => {
            if let Some(f) = s.format {
                idle::remember(idle::Format { width: f.width, height: f.height, fps: f.fps });
            }
        }
        Some(_) => {}
    }
}

/// What Auto webcam finds as it looks at the webcam.
pub(crate) struct Look {
    pub seen: Seen,
    /// A webcam that gives way does so to the headset.
    for_headset: bool,
    /// The camera the player chose.
    saved: Option<String>,
}

/// None while HeadStart's settings do not read.
pub(crate) fn look(state: &App, now: Instant) -> Option<Look> {
    let read = state.settings_with(|f| {
        let w = f.webcam();
        (f.webcam_auto_on(), w.send_port, w.camera)
    });
    let (auto_on, send_port, saved) = read.ok()?;
    let games = !state.relays.lock().is_empty();
    let (running, own, since, sent) = match state.webcam.lock().as_ref() {
        Some(r) if r.running() => (true, r.source(), Some(r.started), r.send_port()),
        _ => (false, None, None, None),
    };
    let waiting = state.webcam_auto.lock().waiting();
    let claimed = crate::headset::claims(state);
    let (auto, stopped, port_open, for_headset, other_heard) = {
        let t = state.tracker.lock();
        // Auto webcam stands in for a tracker missing from player one's port, which a webcam
        // sending to another app or to another player does not.
        let auto = auto_on && player_for(send_port, t.port) == Some(1);
        // A webcam that gave way waits on the port it would send to again.
        let watched = if waiting && !running { player_for(send_port, t.port) } else { watched_player(running, own, sent, t.port) };
        let headset = headset_takes(claimed, watched);
        // A headset that waits for the webcam to let player one go sends nothing meanwhile.
        let heard = if headset { Some(now) } else { other_heard(&t, watched, |from, _| Some(from) == own) };
        let outside = other_heard(&t, watched, |from, at| state.shaping.ours(from, at));
        (auto, t.stopped, t.receivers[0].is_some(), stops_for_headset(headset, now, outside), heard)
    };
    Some(Look { seen: Seen { auto: auto && !stopped, games, port_open, running_since: since, other_heard }, for_headset, saved })
}

/// One look by Auto webcam at the webcam, from the auto thread.
pub fn auto_step(app: &AppHandle) {
    let _one = STARTING.lock();
    let state = app.state::<App>();
    let now = Instant::now();
    let Some(Look { seen, for_headset, saved }) = look(&state, now) else { return };
    let waiting = state.webcam_auto.lock().waiting();
    let act = state.webcam_auto.lock().step(now, seen);
    let done_waiting = waiting && !state.webcam_auto.lock().waiting();
    match act {
        Act::Nothing => {}
        Act::Stop => {
            end(&state);
            state.reconcile();
            crate::applog::settled("auto webcam");
            crate::applog::line("auto webcam stopped the webcam");
        }
        Act::GiveWay => {
            end(&state);
            state.reconcile();
            crate::applog::settled("auto webcam");
            if for_headset {
                state.webcam_auto.lock().gave_way_to_headset();
                crate::applog::line("stopped the webcam: the headset tracks the head now");
            } else {
                crate::applog::line("stopped the webcam: another tracker is sending to the port it sent to");
            }
        }
        Act::Resume => match auto_camera(saved) {
            Ok(Some(camera)) => match start_held(app, camera.clone()) {
                Ok(()) => {
                    state.webcam_auto.lock().resumed();
                    state.reconcile();
                    crate::applog::settled("auto webcam");
                    crate::applog::line(&format!("started the webcam again on {camera}: the tracker it stopped for went quiet"));
                }
                Err(e) => {
                    state.webcam_auto.lock().not_resumed(msg!("webcam.auto.not_resumed").because(&e));
                    crate::applog::line(&format!("could not start the webcam again after the tracker it stopped for went quiet: {e}"));
                }
            },
            Ok(None) => {
                state.webcam_auto.lock().not_resumed(msg!("webcam.auto.not_plugged_in"));
                crate::applog::line("could not start the webcam again after the tracker it stopped for went quiet: its camera is not plugged in");
            }
            Err(e) => {
                state.webcam_auto.lock().not_resumed(msg!("webcam.auto.not_resumed").because(&e));
                crate::applog::line(&format!("could not start the webcam again: could not list the cameras: {e}"));
            }
        },
        Act::Start => match auto_camera(saved) {
            Ok(Some(camera)) => match start_held(app, camera.clone()) {
                Ok(()) => {
                    state.webcam_auto.lock().started();
                    state.reconcile();
                    crate::applog::settled("auto webcam");
                    crate::applog::line(&format!("auto webcam started the webcam on {camera}: no other tracker was sending"));
                }
                Err(e) => {
                    state.webcam_auto.lock().hold(now);
                    // What webcam_pack logs says it once; its percentage would be a line each time.
                    if webcam_pack::dir().is_ok() {
                        crate::applog::line_when_changed("auto webcam", &format!("auto webcam could not start the webcam: {e}"));
                    }
                }
            },
            Ok(None) => state.webcam_auto.lock().hold(now),
            Err(e) => {
                state.webcam_auto.lock().hold(now);
                crate::applog::line_when_changed("auto webcam", &format!("auto webcam could not list the cameras: {e}"));
            }
        },
    }
    // The port was held open for the wait (`Auto::waiting`), and may not be wanted now.
    if done_waiting {
        state.reconcile();
    }
}

/// What the webcam's last session found (its centre, and the field of view it measured), kept
/// with the camera, so a new session on that camera (a port change, a stop and start) starts
/// from it.
pub struct Kept {
    camera: String,
    session: headstart_webcam::session::Kept,
}

/// Keeps what a session about to end found.
fn keep(state: &App, ending: &Running) {
    *state.webcam_kept.lock() = Some(Kept { camera: ending.camera.clone(), session: ending.session.kept() });
}

/// Ends the webcam's session, keeping what it found.
pub fn end(state: &App) {
    let old = state.webcam.lock().take();
    if let Some(old) = old {
        keep(state, &old);
        drop(old);
        state.shaping.webcam_ended();
    }
}

#[derive(Serialize)]
pub struct WebcamView {
    settings: WebcamValues,
    /// The session last started, still running or stopped with its reason.
    session: Option<SessionView>,
    /// What Auto webcam last did with the webcam, or why the webcam stopped for another
    /// tracker, while it still holds.
    auto: Option<Msg>,
    /// A session runs and its poses go into Headstart's tracker port, not another app's.
    feeds_headstart: bool,
    /// The id of the camera a running session is on.
    camera: Option<String>,
    /// What other apps can see of HeadStart Camera.
    share: ShareView,
}

#[derive(Serialize)]
struct SessionView {
    #[serde(flatten)]
    state: SessionState,
    /// Why the session stopped, if it stopped on its own.
    error: Option<Msg>,
}

impl SessionView {
    fn of(mut state: SessionState) -> SessionView {
        let error = state.error.take().map(|e| stopped(&e));
        SessionView { state, error }
    }
}

fn stopped(e: &Failure) -> Msg {
    let why = match e.problem {
        Problem::Missing => msg!("webcam.error.missing"),
        Problem::Busy => msg!("webcam.error.busy"),
        Problem::Denied if cfg!(windows) => msg!("webcam.error.denied_windows"),
        Problem::Denied => msg!("webcam.error.denied_linux"),
        Problem::NoPicture => msg!("webcam.error.no_picture"),
        Problem::Other => return e.text.clone().into(),
    };
    why.because(&e.text)
}

/// Player one when there is no send port, the player whose port it is when it is one of
/// Headstart's `tracker_port` to `tracker_port + PLAYERS - 1`, and None for any other port.
fn player_for(send_port: Option<u16>, tracker_port: u16) -> Option<u8> {
    let Some(port) = send_port else { return Some(1) };
    let n = u32::from(port).checked_sub(u32::from(tracker_port))?;
    (n < crate::tracker::PLAYERS as u32).then(|| n as u8 + 1)
}

/// Whether a running session that sends to `sent` starts again for settings whose send port is
/// `wanted`, read after the tracker port may have moved: a session with no send port follows
/// the tracker port, and one the file now gives another send port follows the file.
pub fn restarts_for(sent: Option<u16>, wanted: Option<u16>) -> bool {
    sent.is_none() || sent != wanted
}

pub(crate) fn view(state: &App) -> Result<WebcamView, String> {
    let camera = state.webcam.lock().as_ref().filter(|r| r.running()).map(|r| r.camera.clone());
    // A running session's field of view is its camera's, which Auto webcam may have picked.
    let settings = state.settings_with(|f| match &camera {
        Some(c) => f.webcam_on(Some(c)),
        None => f.webcam(),
    })?;
    let tracker_port = state.tracker.lock().port;
    // One guard for both reads: parking_lot does not re-enter, and a temporary guard lives to
    // the end of its statement, so a second webcam.lock() in the same expression waits on
    // itself. webcam_state calls this on the main thread.
    let (session, feeds_headstart) = {
        let running = state.webcam.lock();
        (running.as_ref().map(|r| r.session.state()), running.as_ref().is_some_and(|r| r.feeds_headstart(tracker_port)))
    };
    let share = session.as_ref().filter(|s| s.running).map(|s| s.share.clone());
    #[cfg(target_os = "linux")]
    let share = share.or_else(|| idle::failure().map(headstart_camera::share::State::Failed));
    let share = ShareView::of(settings.share, share.as_ref());
    let session = session.map(SessionView::of);
    let auto = state.webcam_auto.lock().note.clone();
    Ok(WebcamView { settings, session, auto, feeds_headstart, camera, share })
}

fn tuning(w: &WebcamValues) -> Tuning {
    Tuning { fov_deg: w.set.fov_deg.then_some(w.fov_deg), knob: w.smoothing, engine: w.engine, moves: w.moves, move_filter: w.move_filter, move_amount: w.move_amount, camera_tilt: w.camera_tilt, share: w.share }
}

pub fn response(w: &WebcamValues) -> Response {
    let mut response = Response::default();
    for axis in Axis::ALL {
        let a = w.response.get(axis);
        *response.axis_mut(axis.runtime()) = AxisResponse { sensitivity: a.sensitivity, curve: a.curve };
    }
    response
}

/// Has a running session that could not share its picture try again.
pub fn share_again(state: &App) {
    if let Some(r) = state.webcam.lock().as_ref() {
        r.session.share_again();
    }
}

/// Gives a running session the field of view, smoothing and response in `file`.
pub fn retune(state: &App, file: &settings::File) {
    if let Some(r) = state.webcam.lock().as_ref() {
        let w = file.webcam_on(Some(&r.camera));
        r.session.set_tuning(tuning(&w));
        r.session.set_response(response(&w));
    }
}

pub const LIBRARY: &str = if cfg!(windows) { "onnxruntime.dll" } else { "libonnxruntime.so" };

fn files(app: &AppHandle) -> Result<Files, Msg> {
    let dir = match webcam_pack::dir()? {
        Some(dir) => dir,
        None => app.path().resolve("webcam", tauri::path::BaseDirectory::Resource).map_err(|e| e.to_string())?,
    };
    Ok(Files { onnxruntime: dir.join(LIBRARY), models: dir.join("models") })
}

fn target(port: u16) -> SocketAddr {
    SocketAddr::V4(SocketAddrV4::new(Ipv4Addr::LOCALHOST, port))
}

/// Held across a start or stop and across each look by Auto webcam and by the headset, so a press
/// of Start or Stop, Auto webcam, a restart and the headset taking over never interleave.
pub(crate) static STARTING: parking_lot::Mutex<()> = parking_lot::Mutex::new(());

/// Starts a session on `camera`, ending the one before it. The caller holds STARTING.
fn start_held(app: &AppHandle, camera: String) -> Result<(), Msg> {
    let state = app.state::<App>();
    let files = files(app)?;
    let (port, send_port, tuning, response) = state.settings_with(|f| {
        let w = f.webcam_on(Some(&camera));
        (f.tracker_port(), f.webcam().send_port, tuning(&w), response(&w))
    })?;
    // Everything that can fail is read before the old session goes.
    let state_dir = settings::dir()?;
    let log = Log::open(&headstart_core::game_files::Known::from_os().map_err(|e| e.to_string())?.logs().join("webcam.log"))?;
    end(&state);
    #[cfg(target_os = "linux")]
    idle::stop();
    // Another camera has another angle and field of view, so what was kept goes for good.
    let kept = state.webcam_kept.lock().take().filter(|k| k.camera == camera).map(|k| k.session).unwrap_or_default();
    if player_for(send_port, port) == Some(1) {
        crate::headset::make_way(&state);
    }
    // A session that ends by itself changes which players the games smooth (player one is
    // left out only while the webcam runs). Its own thread must not wait on App's locks: a
    // stop that drops the session joins that thread.
    let handle = app.clone();
    // The session thread calls or drops this as it finishes, which lets the class go.
    let priority = HighPriority::take();
    let ended: Box<dyn FnOnce() + Send> = Box::new(move || {
        drop(priority);
        std::thread::spawn(move || handle.state::<App>().reconcile());
    });
    let session = state.shaping.starting_webcam(|| Session::start(files, state_dir, camera.clone(), target(send_port.unwrap_or(port)), tuning, response, kept, ended, log));
    *state.webcam.lock() = Some(Running { session, camera, started: Instant::now(), send_port });
    Ok(())
}

/// Points a running session at a new tracker port or port to send to. The sender's address
/// is fixed for its life, so the session starts again on the same camera.
pub fn retarget(app: &AppHandle) -> Result<(), Msg> {
    // Held from the look at the session to its restart, so a stop in between is not undone.
    let _one = STARTING.lock();
    let camera = match app.state::<App>().webcam.lock().as_ref() {
        Some(r) if r.running() => r.camera.clone(),
        _ => return Ok(()),
    };
    start_held(app, camera.clone())?;
    crate::applog::line(&format!("the webcam started again on {camera} for a new port"));
    Ok(())
}

#[tauri::command]
pub async fn webcam_cameras(state: State<'_, App>) -> Result<Vec<CameraInfo>, String> {
    state.ready()?;
    tauri::async_runtime::spawn_blocking(|| {
        let _mf = MfThread::init().map_err(|e| e.to_string())?;
        camera::list().map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
pub fn webcam_state(state: State<'_, App>) -> Result<WebcamView, String> {
    view(&state)
}

/// Starts the webcam tracker, and the tracker port with it if the user had stopped it and
/// the webcam's poses arrive through one of Headstart's ports, not another app's. The page stores the camera as a setting
/// first, so a refusal for a hand-edited settings.toml reaches it as one.
#[tauri::command]
pub async fn start_webcam(app: AppHandle, camera: String) -> Result<WebcamView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        start_by_hand(&app, camera)?;
        Ok(view(&app.state::<App>())?)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Starts the webcam by hand, with Auto webcam leaving it to the user.
pub fn start_by_hand(app: &AppHandle, camera: String) -> Result<(), Msg> {
    let state = app.state::<App>();
    state.ready()?;
    webcam_pack::try_again();
    {
        let _one = STARTING.lock();
        start_held(app, camera.clone())?;
        state.webcam_auto.lock().started_by_hand();
    }
    crate::applog::line(&format!("the webcam was started by hand on {camera}"));
    open_port_for_webcam(&state);
    Ok(())
}

/// Moves a running webcam session to `camera`. The page stores the camera as a setting first.
#[tauri::command]
pub async fn move_webcam(app: AppHandle, camera: String) -> Result<WebcamView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        move_to(&app, camera)?;
        Ok(view(&app.state::<App>())?)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Moves a running session to another camera and leaves the rest as it was: Auto webcam keeps
/// its hold on a session it started, and a tracker port the user stopped stays stopped. Does
/// nothing while no session runs, so a stop that came first is not undone.
pub fn move_to(app: &AppHandle, camera: String) -> Result<(), Msg> {
    let state = app.state::<App>();
    state.ready()?;
    let from = {
        let _one = STARTING.lock();
        let from = match state.webcam.lock().as_ref() {
            Some(r) if r.running() && r.camera != camera => r.camera.clone(),
            _ => return Ok(()),
        };
        start_held(app, camera.clone())?;
        from
    };
    crate::applog::line(&format!("the webcam moved from {from} to {camera}"));
    state.reconcile();
    Ok(())
}

/// Opens a tracker port the user had stopped when a running webcam session sends into it,
/// and reconciles the port either way.
pub fn open_port_for_webcam(state: &App) {
    let _one = state.reconciling.lock();
    let old = {
        let tracker_port = state.tracker.lock().port;
        let to_headstart = state.webcam.lock().as_ref().is_some_and(|r| r.player(tracker_port).is_some());
        let mut t = state.tracker.lock();
        if t.stopped && to_headstart {
            t.stopped = false;
            t.close()
        } else {
            Vec::new()
        }
    };
    drop(old);
    state.reconcile_held();
}

#[tauri::command]
pub async fn stop_webcam(app: AppHandle) -> Result<WebcamView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        stop_by_hand(&state)?;
        view(&state)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Stops the webcam by hand: Auto webcam leaves it
/// stopped until no game is on.
pub fn stop_by_hand(state: &App) -> Result<(), String> {
    state.ready()?;
    {
        let _one = STARTING.lock();
        state.webcam_auto.lock().stopped_by_hand();
        end(state);
    }
    crate::applog::line("the webcam was stopped by hand");
    state.reconcile();
    Ok(())
}

/// The latest preview frame: width and height as u32 and the frame-to-preview scale as
/// f32, all little-endian, then one luma byte per pixel. Empty before the first frame.
#[tauri::command]
pub fn webcam_preview(state: State<'_, App>) -> Result<tauri::ipc::Response, String> {
    state.ready()?;
    let preview: Option<Arc<Preview>> = state.webcam.lock().as_ref().and_then(|r| r.session.preview());
    let Some(p) = preview else { return Ok(tauri::ipc::Response::new(Vec::new())) };
    let mut out = Vec::with_capacity(12 + p.luma.len());
    out.extend_from_slice(&(p.width as u32).to_le_bytes());
    out.extend_from_slice(&(p.height as u32).to_le_bytes());
    out.extend_from_slice(&p.scale.to_le_bytes());
    out.extend_from_slice(&p.luma);
    Ok(tauri::ipc::Response::new(out))
}

/// The head before the response, and what goes to the games for it: player one's, from the running
/// webcam's last tracked frame or the last pose of another tracker the response shaped. A webcam
/// that sends elsewhere is shown only while there is no such pose. None while there is neither.
#[tauri::command]
pub fn response_poses(state: State<'_, App>) -> Result<Option<Poses>, String> {
    poses(&state)
}

pub fn poses(state: &App) -> Result<Option<Poses>, String> {
    let port = state.settings_with(settings::File::tracker_port)?;
    let (webcam, plays_first) = match state.webcam.lock().as_ref().filter(|r| r.running()) {
        Some(r) => (r.session.poses(), r.player(port) == Some(1)),
        None => (None, false),
    };
    if plays_first {
        return Ok(webcam);
    }
    let shaped = state.tracker.lock().receivers[0].as_ref().and_then(|r| r.shaped());
    Ok(shaped.map(|(head, sent)| Poses { head: axes(&head), sent: axes(&sent) }).or(webcam))
}

fn axes(p: &headstart_core::opentrack::Pose) -> Axes<f64> {
    Axes { yaw: p.yaw, pitch: p.pitch, roll: p.roll, x: p.x, y: p.y, z: p.z }
}

/// headcam.app, where the free Headcam phone tracker is.
#[tauri::command]
pub fn open_headcam_site(state: State<'_, App>) -> Result<(), String> {
    state.ready()?;
    tauri_plugin_opener::open_url("https://headcam.app", None::<&str>).map_err(|e| e.to_string())
}

/// This PC's address on the network its default route leaves by, for a tracker on
/// another device to send to. Connecting a UDP socket picks the route and sends nothing.
#[tauri::command]
pub fn lan_address(state: State<'_, App>) -> Result<String, String> {
    state.ready()?;
    let socket = std::net::UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).map_err(|e| e.to_string())?;
    socket.connect((Ipv4Addr::new(192, 0, 2, 1), 9)).map_err(|e| format!("this PC has no route to a network: {e}"))?;
    Ok(socket.local_addr().map_err(|e| e.to_string())?.ip().to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// When every running session in these tests started: well before any packet they hear.
    fn session_start() -> Instant {
        static AT: LazyLock<Instant> = LazyLock::new(|| Instant::now().checked_sub(Duration::from_secs(60)).unwrap());
        *AT
    }

    fn seen(games: bool, running: bool, other_heard: Option<Instant>) -> Seen {
        Seen { auto: true, games, port_open: true, running_since: running.then(session_start), other_heard }
    }

    fn secs(t: Instant, s: f64) -> Instant {
        t + Duration::from_secs_f64(s)
    }

    /// Steps once a second from `t0` to `until` seconds, returning the first act that is not
    /// Nothing and when.
    fn run(a: &mut Auto, t0: Instant, until: u64, s: impl Fn(Instant) -> Seen) -> Option<(u64, Act)> {
        (0..=until).find_map(|i| {
            let now = secs(t0, i as f64);
            let act = a.step(now, s(now));
            (act != Act::Nothing).then_some((i, act))
        })
    }

    #[test]
    fn a_reload_restarts_a_session_whose_send_port_the_file_changed() {
        assert!(restarts_for(None, None), "no send port follows the tracker port");
        assert!(restarts_for(None, Some(5000)), "a send port added by hand");
        assert!(restarts_for(Some(5000), Some(6000)), "a send port changed by hand");
        assert!(restarts_for(Some(5000), None), "a send port taken out by hand");
        assert!(!restarts_for(Some(5000), Some(5000)), "the same send port does not care where the tracker port is");
    }

    #[test]
    fn a_game_with_no_tracker_sending_gets_the_webcam_after_three_quiet_seconds() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        assert_eq!(run(&mut a, t0, 10, |_| seen(true, false, None)), Some((3, Act::Start)));
    }

    #[test]
    fn no_game_no_auto_mode_or_a_closed_port_gets_no_webcam() {
        let t0 = Instant::now();
        assert_eq!(run(&mut Auto::default(), t0, 10, |_| seen(false, false, None)), None);
        assert_eq!(run(&mut Auto::default(), t0, 10, |_| Seen { auto: false, ..seen(true, false, None) }), None);
        assert_eq!(run(&mut Auto::default(), t0, 10, |_| Seen { port_open: false, ..seen(true, false, None) }), None);
    }

    #[test]
    fn a_tracker_already_sending_keeps_the_webcam_off() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        assert_eq!(run(&mut a, t0, 20, |now| seen(true, false, Some(now))), None, "a phone sending all along");
        // The phone stops at 20 s. A pause is not a tracker gone: the webcam waits 10 s.
        let stopped = secs(t0, 20.0);
        assert_eq!(run(&mut a, stopped, 40, |_| seen(true, false, Some(stopped))), Some((10, Act::Start)));
    }

    #[test]
    fn the_headset_takes_player_one_from_a_webcam_and_no_other() {
        assert!(headset_takes(true, Some(1)));
        assert!(!headset_takes(true, Some(2)), "a phone that stops player two's webcam is not the headset");
        assert!(!headset_takes(true, None));
        assert!(!headset_takes(false, Some(1)));
    }

    #[test]
    fn a_webcam_stops_for_the_other_tracker_the_headset_gives_way_to_itself() {
        let now = secs(session_start(), 60.0);
        let ago = |s: f64| Some(secs(session_start(), 60.0 - s));
        assert!(stops_for_headset(true, now, None));
        assert!(!stops_for_headset(true, now, ago(0.1)));
        assert!(!stops_for_headset(true, now, ago(9.0)), "a tracker that pauses is not gone");
        assert!(stops_for_headset(true, now, ago(10.0)));
        assert!(!stops_for_headset(false, now, None));
    }

    /// The headset asks for the port with every look for as long as it shows a game.
    #[test]
    fn the_headset_stops_a_webcam_started_by_hand_which_comes_back_once_the_headset_is_done() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert_eq!(run(&mut a, t0, 5, |now| seen(true, true, Some(now))), Some((0, Act::GiveWay)));
        a.gave_way_to_headset();
        assert_eq!(a.note.as_ref().map(|n| n.key), Some("webcam.auto.gave_way_headset"));
        assert_eq!(run(&mut a, secs(t0, 1.0), 60, |now| seen(true, false, Some(now))), None, "while the headset is in use");
        let done = secs(t0, 61.0);
        assert_eq!(run(&mut a, done, 60, |_| seen(true, false, Some(done))), Some((10, Act::Resume)));
    }

    #[test]
    fn another_tracker_starting_stops_the_webcam_auto_mode_started() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        assert_eq!(a.step(secs(t0, 3.0), seen(true, false, None)), Act::Nothing);
        assert_eq!(a.step(secs(t0, 6.0), seen(true, false, None)), Act::Start);
        a.started();
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().starts_with("Started by Auto webcam")));
        assert_eq!(a.step(secs(t0, 7.0), seen(true, true, None)), Act::Nothing);
        let phone = secs(t0, 7.5);
        assert_eq!(a.step(secs(t0, 8.0), seen(true, true, Some(phone))), Act::GiveWay);
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().contains("another tracker")));
        assert_eq!(a.step(secs(t0, 9.0), seen(true, false, Some(phone))), Act::Nothing, "not started again while it sends");
        assert_eq!(run(&mut a, secs(t0, 10.0), 7, |_| seen(true, false, Some(phone))), None, "a phone that pauses is not gone");
        assert_eq!(run(&mut a, secs(t0, 17.0), 5, |_| seen(true, false, Some(phone))), Some((1, Act::Start)), "10 s after the phone stopped, the webcam comes back");
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().contains("another tracker")), "the note holds until the webcam starts again");
        a.started();
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().starts_with("Started by Auto webcam")), "the start says why");
        assert_eq!(a.step(secs(t0, 40.0), seen(false, true, None)), Act::Stop);
        assert_eq!(a.note, None, "the note goes with the last game");
    }

    #[test]
    fn the_last_game_closing_stops_the_webcam_auto_mode_started() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started();
        assert_eq!(a.step(t0, seen(true, true, None)), Act::Nothing);
        assert_eq!(a.step(secs(t0, 1.0), seen(false, true, None)), Act::Stop);
        assert_eq!(a.note, None);
    }

    #[test]
    fn turning_auto_start_off_stops_the_webcam_auto_mode_started_and_on_starts_it_again() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started();
        assert_eq!(a.step(t0, seen(true, true, None)), Act::Nothing);
        let off = |running| Seen { auto: false, ..seen(true, running, None) };
        assert_eq!(a.step(secs(t0, 1.0), off(true)), Act::Stop);
        assert_eq!(a.note, None);
        assert_eq!(run(&mut a, secs(t0, 2.0), 10, |_| off(false)), None);
        assert_eq!(run(&mut a, secs(t0, 13.0), 10, |_| seen(true, false, None)), Some((3, Act::Start)));
    }

    #[test]
    fn a_webcam_started_by_hand_runs_while_nothing_else_sends() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert_eq!(run(&mut a, t0, 10, |_| seen(false, true, None)), None);
        assert_eq!(run(&mut a, t0, 10, |_| seen(true, true, None)), None);
    }

    #[test]
    fn another_tracker_sending_stops_a_webcam_started_by_hand_and_it_comes_back_once_that_tracker_is_quiet() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        // A Tobii through OpenTrack sends from 4.5 s to 20 s, with Auto webcam off.
        let tobii = |now: Instant| (now >= secs(t0, 4.5)).then(|| now.min(secs(t0, 20.0)));
        let off = |games, running, now| Seen { auto: false, ..seen(games, running, tobii(now)) };
        assert_eq!(run(&mut a, t0, 10, |now| off(true, true, now)), Some((5, Act::GiveWay)));
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().contains("another tracker")));
        assert_eq!(run(&mut a, secs(t0, 6.0), 23, |now| off(false, false, now)), None, "not back while it sends, nor while it pauses");
        assert!(a.note.is_some(), "the note outlasts the last game while the webcam waits");
        assert_eq!(a.step(secs(t0, 30.0), off(false, false, secs(t0, 30.0))), Act::Resume, "ten seconds after the Tobii's last packet");
        a.resumed();
        assert_eq!(run(&mut a, secs(t0, 31.0), 60, |now| off(false, true, now)), None, "it runs on as a webcam started by hand");
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().starts_with("The webcam started again")), "the note outlasts the games");
        assert_eq!(a.step(secs(t0, 92.0), off(false, false, secs(t0, 92.0))), Act::Nothing);
        assert_eq!(a.note, None, "the note goes with the session that came back");
    }

    #[test]
    fn a_webcam_that_could_not_come_back_says_so_past_the_last_game() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert_eq!(a.step(t0, seen(false, true, Some(t0))), Act::GiveWay);
        assert_eq!(a.step(secs(t0, 11.0), seen(false, false, Some(t0))), Act::Resume);
        a.not_resumed(msg!("webcam.auto.not_plugged_in"));
        assert_eq!(run(&mut a, secs(t0, 12.0), 30, |_| seen(false, false, Some(t0))), None);
        assert!(a.note.as_ref().is_some_and(|n| n.to_string().ends_with("its camera is not plugged in")));
    }

    #[test]
    fn auto_webcam_does_not_start_a_webcam_that_gave_way_while_its_port_forgot_the_tracker() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert_eq!(a.step(t0, seen(true, true, Some(t0))), Act::GiveWay);
        // The tracker port moved: the new receiver has heard nobody.
        assert_eq!(run(&mut a, secs(t0, 1.0), 8, |_| seen(true, false, None)), None);
        assert_eq!(a.step(secs(t0, 10.0), seen(true, false, None)), Act::Resume, "ten seconds after the last packet the rule saw");
    }

    #[test]
    fn a_webcam_that_gave_way_does_not_come_back_once_the_user_has_started_or_stopped_it() {
        let t0 = Instant::now();
        let phone = Some(t0);
        for by_hand in [Auto::started_by_hand, Auto::stopped_by_hand] {
            let mut a = Auto::default();
            a.started_by_hand();
            assert_eq!(a.step(t0, Seen { auto: false, ..seen(true, true, phone) }), Act::GiveWay);
            by_hand(&mut a);
            assert_eq!(run(&mut a, secs(t0, 1.0), 60, |_| Seen { auto: false, ..seen(true, false, phone) }), None);
        }
    }

    /// The port is kept open while the webcam waits (`Auto::waiting`), so closed means stopped by the user.
    #[test]
    fn a_webcam_that_gave_way_does_not_come_back_into_a_port_the_user_stopped() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert_eq!(a.step(t0, seen(false, true, Some(t0))), Act::GiveWay);
        assert_eq!(run(&mut a, secs(t0, 1.0), 60, |_| Seen { port_open: false, ..seen(false, false, Some(t0)) }), None);
    }

    #[test]
    fn a_webcam_waits_from_giving_way_until_it_comes_back() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        assert!(!a.waiting());
        assert_eq!(a.step(t0, seen(false, true, Some(t0))), Act::GiveWay);
        assert!(a.waiting());
        assert_eq!(a.step(secs(t0, 11.0), seen(false, false, Some(t0))), Act::Resume);
        assert!(!a.waiting());
    }

    #[test]
    fn a_tracker_last_heard_longer_ago_than_live_does_not_stop_the_webcam() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started_by_hand();
        let long_ago = t0 - Duration::from_secs(5);
        assert_eq!(a.step(t0, seen(true, true, Some(long_ago))), Act::Nothing);
    }

    #[test]
    fn a_webcam_stopped_by_hand_stays_off_until_no_game_is_on() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started();
        a.stopped_by_hand();
        assert_eq!(run(&mut a, t0, 30, |_| seen(true, false, None)), None);
        assert_eq!(a.step(secs(t0, 31.0), seen(false, false, None)), Act::Nothing);
        assert_eq!(run(&mut a, secs(t0, 32.0), 10, |_| seen(true, false, None)), Some((3, Act::Start)), "the next game gets it");
    }

    #[test]
    fn a_webcam_that_stopped_by_itself_or_no_camera_waits_before_trying_again() {
        let t0 = Instant::now();
        let mut a = Auto::default();
        a.started();
        assert_eq!(a.step(t0, seen(true, false, None)), Act::Nothing, "the session ended by itself");
        assert_eq!(run(&mut a, secs(t0, 1.0), 28, |_| seen(true, false, None)), None);
        assert_eq!(run(&mut a, secs(t0, 30.0), 10, |_| seen(true, false, None)), Some((3, Act::Start)));
        a.hold(secs(t0, 33.0));
        assert_eq!(run(&mut a, secs(t0, 34.0), 28, |_| seen(true, false, None)), None, "no camera was found");
    }

    #[test]
    fn the_port_watched_is_the_one_the_running_webcam_sends_into() {
        let own = Some(target(50000));
        assert_eq!(watched_player(false, None, None, 4242), Some(1), "no webcam: player one's, where Auto webcam would send");
        assert_eq!(watched_player(true, own, None, 4242), Some(1));
        assert_eq!(watched_player(true, own, Some(4242), 4242), Some(1));
        assert_eq!(watched_player(true, own, Some(4243), 4242), Some(2));
        assert_eq!(watched_player(true, own, Some(9000), 4242), None, "another app's port reaches no game through HeadStart");
        assert_eq!(watched_player(true, None, Some(4243), 4242), None, "before its sender opens its packets cannot be told apart");
    }

    #[test]
    fn the_webcam_view_returns_without_waiting_on_its_own_lock() {
        let app: &'static App = Box::leak(Box::new(crate::testing::auto_app()));
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || tx.send(view(app).map(|_| ())).unwrap());
        let got = rx.recv_timeout(Duration::from_secs(5)).expect("the webcam view did not return in 5 s");
        got.unwrap();
    }
}
