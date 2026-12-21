// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! One webcam tracking session: the camera on a thread of its own, its frames given to
//! headshot-runtime's session ([`headshot_host`]) on another, which tracks the head, keeps the
//! centre and measures the camera. Each pose goes out over UDP the moment it is made, and what
//! there is to show is kept for the window.

use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_camera::share::{self, Share};
use headstart_camera::tap::Tap;
use serde::{Deserialize, Serialize};

use headshot::calibration::Tick;
use headshot::camera_fov::{listed_fov, DEFAULT_FOV_DEG};
use headshot::camera_tilt::CameraTilt;
use headshot::output::WEBCAM_SMOOTHING;
use headshot::response::Response;
use headshot::smoothing::Engine;
use headshot::tracker::{PoseReads, Status};
use headshot_host::camera::{CameraInfo, Opened};
use headshot_host::{Backend, Command, Config, FovSource, FovState, FrameReport, Inbox, Out, Ready};
use headshot_ort::{now_ns, Files};

use crate::broadcast::{Sender, SenderState};
use crate::camera::{Camera, Exposure, Focus, Format, MfThread};
use crate::log::Log;
use crate::response::Axes;

const PREVIEW_INTERVAL: Duration = Duration::from_millis(66);
/// How long a read waits before the loop looks at the stop flag again.
const READ_TIMEOUT: Duration = Duration::from_millis(100);
/// A camera this long without a picture is reported.
const NO_PICTURE_REPORT: Duration = Duration::from_secs(2);
/// A camera this long without a picture is closed and opened again: past the report, so the
/// gap shows first, and soon enough that a stalled camera costs seconds of tracking.
const REOPEN_AFTER: Duration = Duration::from_secs(5);
/// Reopens in a row that bring no picture before the session ends: past that, reopening is
/// not bringing the camera back, and the session's error says so instead.
const MAX_REOPENS: u32 = 3;
/// How long the state reports a missed press.
const MISSED_SHOWN_MS: u64 = 5000;
const PREVIEW_MAX_WIDTH: usize = 320;

/// The filter that smooths a moving head after Headlock, which passes a move through as read.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum MoveFilter {
    OneEuro,
    Accela,
    Off,
}

impl MoveFilter {
    /// [`WEBCAM_SMOOTHING`]'s.
    pub fn webcam_default() -> MoveFilter {
        match WEBCAM_SMOOTHING.after_engine {
            Engine::OneEuro => MoveFilter::OneEuro,
            Engine::Accela => MoveFilter::Accela,
            other => unreachable!("the runtime's filter after Headlock is One Euro or Accela, not {other:?}"),
        }
    }
}

/// The settings that can change while a session runs.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Tuning {
    /// The camera's diagonal field of view the player set, degrees; None finds it: the one its
    /// maker lists, or else the one measured with its tilt.
    pub fov_deg: Option<f64>,
    /// Smoothing, 0 lightest to 1 heaviest.
    pub knob: f64,
    /// The filter that smooths the pose; off, the sender gets it as tracked.
    pub engine: Engine,
    /// How firmly Headlock holds an axis the head is not moving while it moves another, 0 not at
    /// all to 1 most.
    pub moves: f64,
    /// The filter run on what Headlock gives, and its amount, 0 for none to 1 heaviest.
    pub move_filter: MoveFilter,
    pub move_amount: f64,
    /// The camera's tilt is measured from its first frames, and again at each press, and the
    /// centre levelled by it.
    pub camera_tilt: bool,
    /// Other apps can pick the camera's picture, as HeadStart Camera.
    pub share: bool,
}

impl Tuning {
    /// What puts the runtime's session, set as `from` (or as it starts, for None), at this tuning.
    fn commands(&self, from: Option<&Tuning>) -> Vec<Command> {
        let mut commands = Vec::new();
        if from.is_none_or(|f| f.smoothing() != self.smoothing()) {
            let (filter, amount, headlock_moves, after_headlock_filter, after_headlock) = self.smoothing();
            commands.push(Command::Smoothing {
                filter: filter.into(),
                amount,
                headlock_moves,
                after_headlock,
                after_headlock_filter: Some(after_headlock_filter.into()),
            });
        }
        let fov_before = from.and_then(|f| f.fov_deg);
        match self.fov_deg {
            Some(fov_deg) if fov_before != Some(fov_deg) => commands.push(Command::Fov(fov_deg)),
            None if fov_before.is_some() => commands.push(Command::FindFov),
            _ => {}
        }
        match (from.is_none_or(|f| f.camera_tilt), self.camera_tilt) {
            (true, false) => commands.push(Command::CameraTilt(false)),
            (false, true) => commands.extend([Command::CameraTilt(true), Command::MeasureTilt]),
            _ => {}
        }
        commands
    }

    /// The smoothing as the runtime takes it: the filter and its amount, how firmly Headlock holds,
    /// and the filter after Headlock and its amount.
    fn smoothing(&self) -> (&'static str, f64, f64, &'static str, f64) {
        let filter = match self.engine {
            Engine::Off => "off",
            Engine::Accela => "accela",
            Engine::OneEuro => "one-euro",
            Engine::Steady => "steady",
            Engine::Headlock => "headlock",
        };
        // The runtime runs no filter after Headlock at 0.
        let (after, amount) = match self.move_filter {
            MoveFilter::OneEuro => ("one-euro", self.move_amount),
            MoveFilter::Accela => ("accela", self.move_amount),
            MoveFilter::Off => ("one-euro", 0.0),
        };
        (filter, self.knob, self.moves, after, amount)
    }
}

/// A small grey copy of the camera frame, for the window to draw.
#[derive(Debug, Clone)]
pub struct Preview {
    pub width: usize,
    pub height: usize,
    /// Frame pixels per preview pixel.
    pub scale: f32,
    pub luma: Vec<u8>,
}

/// One tracked frame's pose either side of the response.
#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct Poses {
    /// The head, after the smoothing.
    pub head: Axes<f64>,
    /// What went out.
    pub sent: Axes<f64>,
}

#[derive(Debug, Clone, Serialize)]
pub struct Recentered {
    /// Milliseconds since the session started.
    pub at_ms: u64,
}

#[derive(Debug, Clone, Serialize)]
pub struct SessionState {
    pub running: bool,
    pub camera: Option<String>,
    pub format: Option<FormatState>,
    pub exposure: Option<Exposure>,
    pub focus: Option<Focus>,
    pub tracker: Option<Status>,
    pub sender: Option<SenderState>,
    /// The session has a centre, kept from an earlier session, taken by itself once the head
    /// held still, or taken at a press.
    pub centred: bool,
    pub last_recenter: Option<Recentered>,
    /// When the last press that found no tracked frame in time was made, milliseconds since
    /// the session started. A later recenter clears it.
    pub recenter_missed: Option<u64>,
    /// Seconds since the camera last sent a picture (or opened), once that passes two.
    pub no_picture_s: Option<f64>,
    /// The camera's diagonal field of view the poses are read at, degrees.
    pub fov_deg: f64,
    /// `fov_deg` was measured from the camera's picture.
    pub fov_measured: bool,
    /// The camera's tilt, with [`Tuning::camera_tilt`].
    pub camera_tilt: Option<TiltState>,
    /// The camera other apps can pick, with [`Tuning::share`]. The app says it in the player's
    /// language (src-tauri/src/webcam.rs).
    #[serde(skip)]
    pub share: share::State,
    /// Why the session stopped, if it stopped on its own. The app says it in the player's
    /// language (src-tauri/src/webcam.rs).
    #[serde(skip)]
    pub error: Option<Failure>,
}

/// What stopped a session, as far as the player can do something about it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Problem {
    /// The camera is not plugged in, or was unplugged.
    Missing,
    /// Another app has the camera.
    Busy,
    /// The system does not let Headstart use the camera.
    Denied,
    /// The camera sends no picture.
    NoPicture,
    Other,
}

/// Why a session stopped, with the English for the log.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
#[error("{text}")]
pub struct Failure {
    pub problem: Problem,
    pub text: String,
}

impl Failure {
    /// The same, with `before` ahead of its text.
    fn after(self, before: &str) -> Failure {
        Failure { text: format!("{before}{}", self.text), ..self }
    }
}

impl From<String> for Failure {
    fn from(text: String) -> Failure {
        Failure { problem: Problem::Other, text }
    }
}

impl From<crate::camera::Error> for Failure {
    fn from(e: crate::camera::Error) -> Failure {
        Failure { problem: e.problem(), text: e.to_string() }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum TiltState {
    Measuring,
    /// The centre is levelled by it. Degrees; pitch is positive for a camera looking up, and
    /// the field of view is the diagonal's, as measured.
    Measured { roll_deg: f64, pitch_deg: f64, fov_deg: f64 },
    /// Tracking goes on with the centre not levelled.
    Failed { reason: String },
}

#[derive(Debug, Clone, Copy, Serialize)]
pub struct FormatState {
    pub width: u32,
    pub height: u32,
    pub fps: f64,
}

impl From<Format> for FormatState {
    fn from(f: Format) -> Self {
        FormatState { width: f.width, height: f.height, fps: f.fps }
    }
}

struct Shared {
    state: SessionState,
    preview: Option<Arc<Preview>>,
    tuning: Tuning,
    response: Response,
    /// The last frame's poses, None for a frame with no head.
    poses: Option<Poses>,
    /// When the session started, on [`now_ns`]'s clock.
    started_ns: i64,
    /// When the recenter key was last pressed.
    pressed_ns: i64,
    /// Sharing that failed is to be tried again.
    share_again: bool,
    kept: Kept,
}

/// What a session hands the next one on its camera.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Kept {
    /// The centre in use, as the runtime writes it.
    centre: Option<String>,
    measured_fov_deg: Option<f64>,
}

impl Shared {
    /// On a camera whose maker lists `listed_fov_deg`.
    fn new(tuning: Tuning, listed_fov_deg: Option<f64>, kept: Kept) -> Shared {
        // What the runtime will say once its models have loaded.
        let known = tuning.fov_deg.or(listed_fov_deg);
        Shared {
            state: SessionState {
                running: true,
                camera: None,
                format: None,
                exposure: None,
                focus: None,
                tracker: None,
                sender: None,
                centred: kept.centre.is_some(),
                last_recenter: None,
                recenter_missed: None,
                no_picture_s: None,
                fov_deg: known.or(kept.measured_fov_deg).unwrap_or(DEFAULT_FOV_DEG),
                fov_measured: known.is_none() && kept.measured_fov_deg.is_some(),
                camera_tilt: None,
                share: share::State::Off,
                error: None,
            },
            preview: None,
            tuning,
            response: Response::default(),
            poses: None,
            started_ns: now_ns(),
            pressed_ns: 0,
            share_again: false,
            kept,
        }
    }

    /// `at_ns` in milliseconds since the session started.
    fn ms(&self, at_ns: i64) -> u64 {
        ((at_ns - self.started_ns) / 1_000_000) as u64
    }

    fn lose_centre(&mut self) {
        self.state.centred = false;
        self.kept.centre = None;
    }

    fn press(&mut self, tracker: &headshot_host::Session) {
        self.pressed_ns = now_ns();
        tracker.send(Command::Recenter);
    }

    /// Takes a missed press down once it has shown for [`MISSED_SHOWN_MS`].
    fn expire_missed(&mut self, now_ns: i64) {
        let now = self.ms(now_ns);
        if self.state.recenter_missed.is_some_and(|at| now >= at + MISSED_SHOWN_MS) {
            self.state.recenter_missed = None;
        }
    }
}

/// What the runtime's session says, on its own thread: each pose goes out, and the rest goes into
/// the state.
struct Tracked<'a> {
    shared: &'a Mutex<Shared>,
    sender: Sender,
    log: &'a Log,
    /// Frames and poses the runtime let go as too old.
    late: (u64, u64),
}

impl Tracked<'_> {
    fn log_late(&self) {
        let (frames, poses) = self.late;
        if frames + poses > 0 {
            self.log.line(format_args!("{frames} frames came too late to use, and {poses} poses were read too late to send"));
        }
    }
}

impl Out for Tracked<'_> {
    fn ready(&mut self, _ready: &Ready) {}

    fn frame(&mut self, frame: &FrameReport) {
        let published = frame.published;
        self.late = (frame.late_frames, frame.late_poses);
        if published.tick == Tick::Recentered {
            self.sender.signal_recenter(frame.now_ns);
        }
        let poses = published.pose.as_ref().map(|head| {
            let sent = self.shared.lock().unwrap().response.apply(head);
            self.sender.send(&sent, frame.now_ns);
            Poses { head: Axes::of(head), sent: Axes::of(&sent) }
        });
        let mut s = self.shared.lock().unwrap();
        s.poses = poses;
        s.state.tracker = Some(frame.status.clone());
        self.sender.refresh(s.state.sender.as_mut().expect("the sender's state is published before the first frame"));
        match published.tick {
            Tick::Nothing => {}
            Tick::Recentered => {
                s.state.last_recenter = Some(Recentered { at_ms: s.ms(frame.now_ns) });
                s.state.recenter_missed = None;
            }
            Tick::Missed => s.state.recenter_missed = Some(s.ms(s.pressed_ns)),
        }
        if let Some(centre) = &published.kept {
            s.kept.centre = Some(centre.clone());
        }
        if published.lock_on < 1.0 {
            s.lose_centre();
        } else {
            s.state.centred = true;
        }
    }

    fn recenter_missed(&mut self, pressed_ns: i64) {
        let mut s = self.shared.lock().unwrap();
        s.state.recenter_missed = Some(s.ms(pressed_ns));
    }

    fn fov(&mut self, fov: &FovState) {
        let mut s = self.shared.lock().unwrap();
        let measured = fov.source == FovSource::Measured;
        if measured && fov.measured_fov_deg != s.kept.measured_fov_deg {
            self.log.line(format_args!("the camera's diagonal field of view is taken as {:.0} degrees, from its picture", fov.fov_deg));
        }
        s.state.fov_deg = fov.fov_deg;
        s.state.fov_measured = measured;
        s.kept.measured_fov_deg = fov.measured_fov_deg;
    }

    fn camera_tilt_measuring(&mut self) {
        self.shared.lock().unwrap().state.camera_tilt = Some(TiltState::Measuring);
    }

    fn camera_tilt(&mut self, tilt: &CameraTilt) {
        self.log.line(format_args!(
            "the camera's tilt: roll {:.1}, pitch {:.1} (up is positive), diagonal field of view {:.0} degrees; the centre is levelled by it",
            tilt.roll_deg, tilt.pitch_deg, tilt.fov_deg
        ));
        self.shared.lock().unwrap().state.camera_tilt = Some(TiltState::Measured { roll_deg: tilt.roll_deg, pitch_deg: tilt.pitch_deg, fov_deg: tilt.fov_deg });
    }

    fn camera_tilt_failed(&mut self, why: String) {
        self.log.line(format_args!("the camera's tilt was not measured, so the centre stays as it was: {why}"));
        self.shared.lock().unwrap().state.camera_tilt = Some(TiltState::Failed { reason: why });
    }

    fn camera_up(&mut self, up: Option<[f64; 3]>) {
        assert!(up.is_none(), "a webcam's tilt is measured, not read from gravity");
        self.shared.lock().unwrap().state.camera_tilt = None;
    }

    fn centre_set(&mut self) {}

    fn centre_refused(&mut self, why: String) {
        self.log.line(format_args!("the centre kept from the last session was dropped: {why}"));
        self.shared.lock().unwrap().lose_centre();
    }

    fn error(&mut self, why: String) {
        self.log.line(format_args!("the tracker: {why}"));
    }

    fn cameras(&mut self, _cameras: Result<Vec<CameraInfo>, String>) {
        unreachable!("{NO_CAMERA}");
    }

    fn started(&mut self, _opened: &Opened) {
        unreachable!("{NO_CAMERA}");
    }

    fn start_failed(&mut self, _why: String) {
        unreachable!("{NO_CAMERA}");
    }

    fn ended(&mut self, _why: String) {
        unreachable!("{NO_CAMERA}");
    }
}

const NO_CAMERA: &str = "the runtime's session is given frames and never asked for a camera of its own";

pub struct Session {
    shared: Arc<Mutex<Shared>>,
    tracker: headshot_host::Session,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl Session {
    /// `state_dir` holds the camera's own settings while the session has changed them.
    /// `response` shapes each pose after the runtime has smoothed it. `kept` is what an
    /// earlier session on the same camera kept, if any. `ended` runs on the session's thread when the session ends without being dropped, as when its
    /// camera fails, after `state` reports it stopped. `log` gets what the camera reports
    /// besides pictures and how the session went.
    #[allow(clippy::too_many_arguments)]
    pub fn start(
        files: Files,
        state_dir: PathBuf,
        camera_id: String,
        target: SocketAddr,
        tuning: Tuning,
        response: Response,
        kept: Kept,
        ended: Box<dyn FnOnce() + Send>,
        log: Log,
    ) -> Session {
        let shared = Arc::new(Mutex::new(Shared { response, ..Shared::new(tuning, listed_fov(&camera_id).map(|l| l.fov_deg), kept) }));
        let stop = Arc::new(AtomicBool::new(false));
        let (tracker, inbox) = headshot_host::session();
        let thread = {
            let (shared, stop, tracker) = (shared.clone(), stop.clone(), tracker.clone());
            std::thread::Builder::new()
                .name("webcam-session".into())
                .spawn(move || {
                    crate::priority::raise_current_thread();
                    let result = run(&files, &state_dir, &camera_id, target, &shared, &stop, (tracker, inbox), &log);
                    match &result {
                        Ok(()) => log.line("the webcam session was stopped"),
                        Err(e) => log.line(format_args!("the webcam session stopped: {e}")),
                    }
                    let result = match (result, log.check()) {
                        (Ok(()), Err(l)) => Err(l.into()),
                        (Err(e), Err(l)) if !e.text.contains(&l) => Err(Failure { text: format!("{e}; and {l}"), ..e }),
                        (result, _) => result,
                    };
                    {
                        let mut s = shared.lock().unwrap();
                        s.state.running = false;
                        if let Err(e) = result {
                            s.state.error = Some(e);
                        }
                    }
                    if !stop.load(Ordering::Acquire) {
                        ended();
                    }
                })
                .expect("spawning the webcam session thread")
        };
        Session { shared, tracker, stop, thread: Some(thread) }
    }

    pub fn state(&self) -> SessionState {
        self.shared.lock().unwrap().state.clone()
    }

    pub fn running(&self) -> bool {
        self.shared.lock().unwrap().state.running
    }

    pub fn centred(&self) -> bool {
        self.shared.lock().unwrap().state.centred
    }

    /// The address the session's poses leave from, once its sender is open.
    pub fn source(&self) -> Option<SocketAddr> {
        self.source_reader()()
    }

    /// Reads [`Session::source`] for as long as it is kept, from any thread.
    pub fn source_reader(&self) -> impl Fn() -> Option<SocketAddr> + Send + Sync + 'static {
        let shared = self.shared.clone();
        move || shared.lock().unwrap().state.sender.as_ref().map(|s| s.local)
    }

    pub fn preview(&self) -> Option<Arc<Preview>> {
        self.shared.lock().unwrap().preview.clone()
    }

    pub fn set_tuning(&self, tuning: Tuning) {
        self.shared.lock().unwrap().tuning = tuning;
    }

    /// The next pose is shaped by `response`.
    pub fn set_response(&self, response: Response) {
        self.shared.lock().unwrap().response = response;
    }

    /// The last frame's head and what was sent for it, None while no head is tracked.
    pub fn poses(&self) -> Option<Poses> {
        self.shared.lock().unwrap().poses
    }

    /// Makes the next tracked frame the centre, if one comes within
    /// [`headshot::calibration::PRESS_WINDOW_NS`]; otherwise the press is reported missed.
    pub fn recenter(&self) {
        self.shared.lock().unwrap().press(&self.tracker);
    }

    /// Tries sharing the camera again, if it failed: what it lacked may be there now.
    pub fn share_again(&self) {
        self.shared.lock().unwrap().share_again = true;
    }

    /// What the next session on this camera starts from, which stays readable after the session
    /// has stopped.
    pub fn kept(&self) -> Kept {
        self.shared.lock().unwrap().kept.clone()
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        if let Some(t) = self.thread.take() {
            t.join().expect("the webcam session thread panicked");
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn run(files: &Files, state_dir: &Path, camera_id: &str, target: SocketAddr, shared: &Mutex<Shared>, stop: &AtomicBool, tracker: (headshot_host::Session, Inbox), log: &Log) -> Result<(), Failure> {
    let _mf = MfThread::init()?;
    let share = {
        let log = log.clone();
        Share::new(Arc::new(move |line: &str| log.line(line)))
    };
    let camera = Camera::open(camera_id, state_dir, log, share.tap())?;
    log.line(format_args!("opened {}", described(&camera)));
    {
        let mut s = shared.lock().unwrap();
        s.state.camera = Some(camera.name.clone());
        s.state.format = Some(camera.format.into());
        s.state.exposure = Some(camera.exposure.clone());
        s.state.focus = Some(camera.focus.clone());
    }
    let (w, h) = (camera.format.width as usize, camera.format.height as usize);
    let shown = (camera.exposure.clone(), camera.focus.clone());
    let mut sharing = Sharing { share, fps: camera.format.fps, asked: false };
    let mut webcam = Webcam { camera: Some(camera), id: camera_id.to_string(), state_dir: state_dir.to_path_buf(), log: log.clone(), shared: sharing.share.tap(), shown };
    let tracked = track(files, w, h, camera_id, target, shared, stop, tracker, &mut webcam, &mut sharing, log);
    // Closed rather than dropped: a camera that stalled may not close cleanly, which is an
    // error for the session to report, not a panic.
    let closed = webcam.close();
    match (tracked, closed) {
        (Ok(()), closed) => Ok(closed?),
        (Err(e), Ok(())) => Err(e),
        (Err(e), Err(c)) => Err(Failure { text: format!("{e}; and {c}"), ..e }),
    }
}

fn described(camera: &Camera) -> String {
    let f = camera.format;
    format!("{}: {}x{} at {:.1} fps, exposure {:?}, focus {:?}", camera.name, f.width, f.height, f.fps, camera.exposure, camera.focus)
}

/// Where the session's frames come from: the camera, or a recording in the tests.
trait Source {
    /// What the log calls it.
    fn name(&self) -> &str;
    /// The next frame's luma and its capture time, or None when none came in
    /// [`READ_TIMEOUT`].
    fn read(&mut self, luma: &mut Vec<u8>) -> Result<Option<i64>, Failure>;
    /// Told after each frame whether the head is tracked. Returns the camera's exposure
    /// and focus, where there is a camera and either changed since they were last returned.
    fn after_frame(&mut self, luma: &[u8], tracking: bool) -> Result<Option<(Exposure, Focus)>, String>;
    /// Closes the source and opens it again, at the same frame size. Returns what it opened,
    /// for the log.
    fn reopen(&mut self) -> Result<String, Failure>;
}

/// The session's camera, which it can close and open again.
struct Webcam {
    /// None only after a reopen failed, which ends the session.
    camera: Option<Camera>,
    id: String,
    state_dir: PathBuf,
    log: Log,
    shared: Arc<Tap<share::Frame>>,
    /// The exposure and focus the session's state shows.
    shown: (Exposure, Focus),
}

impl Webcam {
    fn camera(&mut self) -> &mut Camera {
        self.camera.as_mut().expect("the session reads only an open camera")
    }

    fn close(self) -> Result<(), String> {
        match self.camera {
            Some(camera) => camera.close().map_err(|e| format!("closing the camera: {e}")),
            None => Ok(()),
        }
    }
}

impl Source for Webcam {
    fn name(&self) -> &str {
        &self.camera.as_ref().expect("the session reads only an open camera").name
    }

    fn read(&mut self, luma: &mut Vec<u8>) -> Result<Option<i64>, Failure> {
        Ok(self.camera().read(luma, READ_TIMEOUT)?)
    }

    fn after_frame(&mut self, luma: &[u8], tracking: bool) -> Result<Option<(Exposure, Focus)>, String> {
        let camera = self.camera.as_mut().expect("the session reads only an open camera");
        camera.after_frame(luma, tracking).map_err(|e| e.to_string())?;
        if camera.exposure == self.shown.0 && camera.focus == self.shown.1 {
            return Ok(None);
        }
        self.shown = (camera.exposure.clone(), camera.focus.clone());
        Ok(Some(self.shown.clone()))
    }

    fn reopen(&mut self) -> Result<String, Failure> {
        let old = self.camera.take().expect("the session reads only an open camera");
        let size = (old.format.width, old.format.height);
        // Closed first: it puts the session's settings back, and the camera opens once.
        old.close().map_err(|e| Failure::from(e).after("closing it: "))?;
        let camera = Camera::open(&self.id, &self.state_dir, &self.log, self.shared.clone()).map_err(|e| Failure::from(e).after("opening it: "))?;
        let (w, h) = (camera.format.width, camera.format.height);
        if (w, h) != size {
            let wrong = format!("it opened at {w}x{h}, not the {}x{} the session runs at", size.0, size.1);
            return Err(match camera.close() {
                Ok(()) => wrong,
                Err(e) => format!("{wrong}, and closing it again failed: {e}"),
            }
            .into());
        }
        let opened = described(&camera);
        self.camera = Some(camera);
        Ok(opened)
    }
}

/// A stretch with no picture: logged, reported once it passes [`NO_PICTURE_REPORT`], and
/// ended by reopening the source [`REOPEN_AFTER`] after it opened, at most [`MAX_REOPENS`]
/// times.
struct Gap {
    last_picture: Instant,
    /// The last picture, or when the last reopen finished, which the next reopen counts from.
    quiet_since: Instant,
    /// The stretch has been logged as begun.
    logged: bool,
    reopens: u32,
}

impl Gap {
    /// Counts from `now`, as if a picture came then.
    fn new(now: Instant) -> Gap {
        Gap { last_picture: now, quiet_since: now, logged: false, reopens: 0 }
    }

    /// Called after each read, with whether it brought a picture and the clock it is timed
    /// on. Returns how long there has been no picture, once that is to be reported. A reopen
    /// that fails, or one too many, is an error.
    fn after_read(&mut self, picture: bool, clock: impl Fn() -> Instant, source: &mut impl Source, log: &Log) -> Result<Option<Duration>, Failure> {
        let now = clock();
        if picture {
            if self.logged {
                log.line(format_args!("{} sent a picture again after {:.1} s without one", source.name(), (now - self.last_picture).as_secs_f64()));
            }
            *self = Gap::new(now);
            return Ok(None);
        }
        let waited = now - self.last_picture;
        if waited < NO_PICTURE_REPORT {
            return Ok(None);
        }
        let name = source.name().to_string();
        if !self.logged {
            log.line(format_args!("{name} has sent no picture for {:.1} s", waited.as_secs_f64()));
            self.logged = true;
        }
        if now - self.quiet_since >= REOPEN_AFTER {
            if self.reopens == MAX_REOPENS {
                log.line(format_args!("giving up on {name}: no picture for {:.1} s through {MAX_REOPENS} reopens", waited.as_secs_f64()));
                let text = format!("{name} sent no picture for {:.0} s, though HeadStart closed it and opened it again {MAX_REOPENS} times", waited.as_secs_f64());
                return Err(Failure { problem: Problem::NoPicture, text });
            }
            log.line(format_args!("closing {name} and opening it again: no picture for {:.1} s", waited.as_secs_f64()));
            match source.reopen() {
                Ok(opened) => log.line(format_args!("opened again: {opened}")),
                Err(e) => {
                    log.line(format_args!("could not open {name} again: {e}"));
                    let problem = if e.problem == Problem::Other { Problem::NoPicture } else { e.problem };
                    let text = format!("{name} sent no picture for {:.0} s, and HeadStart could not open it again: {e}", waited.as_secs_f64());
                    return Err(Failure { problem, text });
                }
            }
            self.reopens += 1;
            self.quiet_since = clock();
        }
        Ok(Some(waited))
    }
}

/// The camera other apps see, at the rate the session's camera opened with.
struct Sharing {
    share: Share,
    fps: f64,
    /// Started since it was last off, whether or not it could: one that failed waits to be asked again.
    asked: bool,
}

impl Sharing {
    /// Follows the settings, and puts how it goes in the session's state.
    fn step(&mut self, on: bool, w: usize, h: usize, shared: &Mutex<Shared>) {
        let again = std::mem::take(&mut shared.lock().unwrap().share_again);
        let failed = matches!(self.share.state(), share::State::Failed(_));
        if on && (!self.asked || again && failed) {
            self.share.start(w as u32, h as u32, self.fps);
        } else if !on && self.asked {
            self.share.stop();
        }
        self.asked = on;
        shared.lock().unwrap().state.share = self.share.state();
    }
}

/// Runs the runtime's session on a thread of its own, and gives it the `w` x `h` frames `source`
/// hands this one until `stop`.
#[allow(clippy::too_many_arguments)]
fn track(
    files: &Files,
    w: usize,
    h: usize,
    camera_id: &str,
    target: SocketAddr,
    shared: &Mutex<Shared>,
    stop: &AtomicBool,
    (tracker, inbox): (headshot_host::Session, Inbox),
    source: &mut impl Source,
    sharing: &mut Sharing,
    log: &Log,
) -> Result<(), Failure> {
    let sender = Sender::start(target).map_err(|e| format!("opening the UDP sender to {target}: {e}"))?;
    let (tuning, kept) = {
        let mut s = shared.lock().unwrap();
        // Published before the first pose goes out, so a reader can always tell this session's
        // poses from another tracker's.
        s.state.sender = Some(sender.state());
        (s.tuning, s.kept.clone())
    };
    tracker.send(Command::PushedCamera { id: camera_id.to_string() });
    kept.measured_fov_deg.into_iter().for_each(|fov_deg| tracker.send(Command::MeasuredFov(fov_deg)));
    tuning.commands(None).into_iter().for_each(|c| tracker.send(c));
    // After the field of view the player set, which a centre of another is refused for.
    kept.centre.into_iter().for_each(|centre| tracker.send(Command::Centre(centre)));
    let config = Config {
        files: files.clone(),
        coreml: PathBuf::new(),
        backend: Backend::OnnxRuntime,
        priority: true,
        fov_deg: None,
        pose_reads: PoseReads::default(),
        camera_tilt: true,
    };
    std::thread::scope(|scope| {
        let tracking = std::thread::Builder::new()
            .name("webcam-tracker".into())
            .spawn_scoped(scope, || {
                let mut tracked = Tracked { shared, sender, log, late: (0, 0) };
                let ran = headshot_host::run(&config, inbox, &mut tracked);
                tracked.log_late();
                ran
            })
            .map_err(|e| format!("starting the tracker's thread: {e}"))?;
        // Dropped after a panic too, or the scope would wait on the tracker's thread for ever.
        let stopping = StopTracker(&tracker);
        let read = read_camera(w, h, &tracker, tuning, shared, || stop.load(Ordering::Acquire) || tracking.is_finished(), source, sharing, log);
        drop(stopping);
        let tracked = tracking.join().unwrap_or_else(|panic| std::panic::resume_unwind(panic));
        read?;
        Ok(tracked?)
    })
}

struct StopTracker<'a>(&'a headshot_host::Session);

impl Drop for StopTracker<'_> {
    fn drop(&mut self) {
        self.0.stop();
    }
}

/// The camera's loop, on the session's thread.
#[allow(clippy::too_many_arguments)]
fn read_camera(
    w: usize,
    h: usize,
    tracker: &headshot_host::Session,
    mut tuning: Tuning,
    shared: &Mutex<Shared>,
    ended: impl Fn() -> bool,
    source: &mut impl Source,
    sharing: &mut Sharing,
    log: &Log,
) -> Result<(), Failure> {
    let mut luma = Vec::new();
    let mut last_preview: Option<Instant> = None;
    let mut gap = Gap::new(Instant::now());
    while !ended() {
        let wanted = shared.lock().unwrap().tuning;
        wanted.commands(Some(&tuning)).into_iter().for_each(|c| tracker.send(c));
        tuning = wanted;
        sharing.step(tuning.share, w, h, shared);
        let picture = source.read(&mut luma)?;
        let no_picture = gap.after_read(picture.is_some(), Instant::now, source, log)?;
        log.check()?;
        let mut preview = None;
        let mut controls = None;
        if let Some(capture_ns) = picture {
            tracker.push_frame(&luma, w, w, h, capture_ns)?;
            let now = Instant::now();
            if last_preview.is_none_or(|t| now - t >= PREVIEW_INTERVAL) {
                last_preview = Some(now);
                preview = Some(Arc::new(downscale(&luma, w, h)));
            }
            let tracking = shared.lock().unwrap().state.tracker.as_ref().is_some_and(|t| t.tracking);
            controls = source.after_frame(&luma, tracking)?;
        }
        let mut s = shared.lock().unwrap();
        s.state.no_picture_s = no_picture.map(|d| d.as_secs_f64());
        if let Some((exposure, focus)) = controls {
            s.state.exposure = Some(exposure);
            s.state.focus = Some(focus);
        }
        if preview.is_some() {
            s.preview = preview;
        }
        s.expire_missed(now_ns());
    }
    Ok(())
}

/// An area-averaged copy at most [`PREVIEW_MAX_WIDTH`] wide.
fn downscale(luma: &[u8], w: usize, h: usize) -> Preview {
    let k = w.div_ceil(PREVIEW_MAX_WIDTH).max(1);
    let (pw, ph) = (w / k, h / k);
    let mut out = vec![0u8; pw * ph];
    for py in 0..ph {
        for px in 0..pw {
            let mut sum = 0u32;
            for y in py * k..py * k + k {
                sum += luma[y * w + px * k..y * w + px * k + k].iter().map(|&v| v as u32).sum::<u32>();
            }
            out[py * pw + px] = (sum / (k * k) as u32) as u8;
        }
    }
    Preview { width: pw, height: ph, scale: k as f32, luma: out }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::broadcast::{PACKET_SIZE, PACKET_SIZE_WITH_TRAILER};
    use headshot::calibration::PRESS_GIVE_UP_NS;
    use headshot::headlock::Signals;
    use headshot::pose::Pose;
    use headshot::publisher::Publisher;
    use std::io::{BufReader, Read};
    use std::net::UdpSocket;
    use std::path::PathBuf;

    /// What the tracker saw of the face's motion, for the engines that do not read it.
    const UNSEEN: Signals = Signals { motion: f32::NAN, flow: None, distance_cm: None };

    #[test]
    fn a_camera_that_could_not_be_shared_is_tried_again_only_when_asked() {
        let tries = Arc::new(std::sync::atomic::AtomicU32::new(0));
        let failed = tries.clone();
        let share = Share::new(Arc::new(move |line: &str| {
            assert!(line.contains("failed"), "{line}");
            failed.fetch_add(1, Ordering::Relaxed);
        }));
        let mut sharing = Sharing { share, fps: 30.0, asked: false };
        let shared = Mutex::new(Shared::new(tuning(), None, Kept::default()));
        // No camera has pictures of an odd size, so each try fails at once.
        let mut steps = |on: bool| (0..5).for_each(|_| sharing.step(on, 3, 3, &shared));
        steps(true);
        assert_eq!(tries.load(Ordering::Relaxed), 1);
        shared.lock().unwrap().share_again = true;
        steps(true);
        assert_eq!(tries.load(Ordering::Relaxed), 2);
        steps(false);
        steps(true);
        assert_eq!(tries.load(Ordering::Relaxed), 3);
    }

    /// A recording read by a closure, with no camera to adjust.
    struct Recording<F>(F);

    impl<F: FnMut(&mut Vec<u8>) -> Result<Option<i64>, String>> Source for Recording<F> {
        fn name(&self) -> &str {
            "the recording"
        }

        fn read(&mut self, luma: &mut Vec<u8>) -> Result<Option<i64>, Failure> {
            Ok((self.0)(luma)?)
        }

        fn after_frame(&mut self, _luma: &[u8], _tracking: bool) -> Result<Option<(Exposure, Focus)>, String> {
            Ok(None)
        }

        fn reopen(&mut self) -> Result<String, Failure> {
            Err("a recording cannot be opened again".to_string().into())
        }
    }

    /// A camera that has stopped sending, and opens again as `reopen_fails` says, taking
    /// `reopen_takes` of `clock`'s time to do it.
    struct Stalled {
        reopens: usize,
        reopen_fails: bool,
        clock: std::rc::Rc<std::cell::Cell<Instant>>,
        reopen_takes: Duration,
    }

    impl Stalled {
        fn new(reopen_fails: bool, reopen_takes: Duration) -> Stalled {
            Stalled { reopens: 0, reopen_fails, clock: std::rc::Rc::new(std::cell::Cell::new(Instant::now())), reopen_takes }
        }

        fn start(&self) -> Instant {
            self.clock.get()
        }

        /// Reads the gap at `at`, on the fake's clock.
        fn read_at(&mut self, gap: &mut Gap, picture: bool, at: Instant, log: &Log) -> Result<Option<Duration>, Failure> {
            self.clock.set(at);
            let clock = self.clock.clone();
            gap.after_read(picture, move || clock.get(), self, log)
        }
    }

    impl Source for Stalled {
        fn name(&self) -> &str {
            "Test Camera"
        }

        fn read(&mut self, _luma: &mut Vec<u8>) -> Result<Option<i64>, Failure> {
            unreachable!("the gap is told what each read brought")
        }

        fn after_frame(&mut self, _luma: &[u8], _tracking: bool) -> Result<Option<(Exposure, Focus)>, String> {
            unreachable!("the gap does not adjust the camera")
        }

        fn reopen(&mut self) -> Result<String, Failure> {
            self.reopens += 1;
            self.clock.set(self.clock.get() + self.reopen_takes);
            if self.reopen_fails {
                return Err("opening it: the device is gone".to_string().into());
            }
            Ok(format!("Test Camera, open {}", self.reopens))
        }
    }

    fn temp_log() -> (tempfile::TempDir, PathBuf, Log) {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("webcam.log");
        let log = Log::open(&path).unwrap();
        (dir, path, log)
    }

    /// The log's lines without their times.
    fn logged(path: &Path) -> Vec<String> {
        std::fs::read_to_string(path).unwrap().lines().map(|l| l.split_once("] ").unwrap().1.to_string()).collect()
    }

    #[test]
    fn a_camera_with_no_picture_is_reported_then_reopened_until_one_comes() {
        let (_dir, path, log) = temp_log();
        let mut camera = Stalled::new(false, Duration::ZERO);
        let t0 = camera.start();
        let at = |ms: u64| t0 + Duration::from_millis(ms);
        let mut gap = Gap::new(t0);
        assert_eq!(camera.read_at(&mut gap, false, at(1900), &log), Ok(None), "under two seconds is not reported");
        assert!(logged(&path).is_empty());
        assert_eq!(camera.read_at(&mut gap, false, at(2000), &log), Ok(Some(Duration::from_millis(2000))));
        assert_eq!(camera.read_at(&mut gap, false, at(4900), &log), Ok(Some(Duration::from_millis(4900))));
        assert_eq!(camera.reopens, 0);
        assert_eq!(camera.read_at(&mut gap, false, at(5000), &log), Ok(Some(Duration::from_millis(5000))));
        assert_eq!(camera.reopens, 1, "five seconds with no picture reopens the camera");
        assert_eq!(camera.read_at(&mut gap, false, at(9900), &log), Ok(Some(Duration::from_millis(9900))), "the reported gap runs on through a reopen");
        assert_eq!(camera.reopens, 1, "the next reopen counts from the last");
        camera.read_at(&mut gap, false, at(10000), &log).unwrap();
        assert_eq!(camera.reopens, 2);
        assert_eq!(camera.read_at(&mut gap, true, at(11500), &log), Ok(None));
        assert_eq!(camera.read_at(&mut gap, false, at(13000), &log), Ok(None), "a picture starts the count again");
        assert_eq!(
            logged(&path),
            [
                "Test Camera has sent no picture for 2.0 s",
                "closing Test Camera and opening it again: no picture for 5.0 s",
                "opened again: Test Camera, open 1",
                "closing Test Camera and opening it again: no picture for 10.0 s",
                "opened again: Test Camera, open 2",
                "Test Camera sent a picture again after 11.5 s without one",
            ]
        );
    }

    #[test]
    fn the_next_reopen_counts_from_when_a_slow_one_finished() {
        let (_dir, _path, log) = temp_log();
        let mut camera = Stalled::new(false, Duration::from_secs(3));
        let t0 = camera.start();
        let at = |ms: u64| t0 + Duration::from_millis(ms);
        let mut gap = Gap::new(t0);
        camera.read_at(&mut gap, false, at(5000), &log).unwrap();
        assert_eq!(camera.reopens, 1);
        camera.read_at(&mut gap, false, at(12900), &log).unwrap();
        assert_eq!(camera.reopens, 1, "the camera opened at 8 s, so the next reopen waits for 13 s");
        camera.read_at(&mut gap, false, at(13000), &log).unwrap();
        assert_eq!(camera.reopens, 2);
    }

    #[test]
    fn a_camera_that_stays_silent_through_its_reopens_ends_the_session() {
        let (_dir, path, log) = temp_log();
        let mut camera = Stalled::new(false, Duration::ZERO);
        let t0 = camera.start();
        let mut gap = Gap::new(t0);
        for reopen in 1..=MAX_REOPENS {
            camera.read_at(&mut gap, false, t0 + REOPEN_AFTER * reopen, &log).unwrap();
        }
        assert_eq!(camera.reopens, MAX_REOPENS as usize);
        let e = camera.read_at(&mut gap, false, t0 + REOPEN_AFTER * (MAX_REOPENS + 1), &log).unwrap_err();
        assert_eq!(e.problem, Problem::NoPicture);
        assert_eq!(e.text, "Test Camera sent no picture for 20 s, though HeadStart closed it and opened it again 3 times");
        assert_eq!(camera.reopens, MAX_REOPENS as usize);
        assert_eq!(logged(&path).last().unwrap(), "giving up on Test Camera: no picture for 20.0 s through 3 reopens");
    }

    #[test]
    fn a_gap_shorter_than_the_report_is_not_logged() {
        let (_dir, path, log) = temp_log();
        let mut camera = Stalled::new(false, Duration::ZERO);
        let t0 = camera.start();
        let mut gap = Gap::new(t0);
        camera.read_at(&mut gap, false, t0 + Duration::from_millis(1500), &log).unwrap();
        camera.read_at(&mut gap, true, t0 + Duration::from_millis(1800), &log).unwrap();
        assert!(logged(&path).is_empty());
    }

    #[test]
    fn a_camera_that_will_not_open_again_ends_the_session() {
        let (_dir, path, log) = temp_log();
        let mut camera = Stalled::new(true, Duration::ZERO);
        let t0 = camera.start();
        let mut gap = Gap::new(t0);
        let e = camera.read_at(&mut gap, false, t0 + Duration::from_secs(5), &log).unwrap_err();
        assert_eq!(e.text, "Test Camera sent no picture for 5 s, and HeadStart could not open it again: opening it: the device is gone");
        assert_eq!(camera.reopens, 1);
        assert_eq!(logged(&path).last().unwrap(), "could not open Test Camera again: opening it: the device is gone");
    }

    fn read_be<const N: usize>(r: &mut impl Read) -> [u8; N] {
        let mut b = [0u8; N];
        r.read_exact(&mut b).unwrap();
        b
    }

    const MS: i64 = 1_000_000;

    fn tuning() -> Tuning {
        Tuning {
            fov_deg: None,
            knob: headshot::smoothing::DEFAULT_KNOB,
            engine: Engine::Accela,
            moves: 0.0,
            move_filter: MoveFilter::webcam_default(),
            move_amount: WEBCAM_SMOOTHING.after_headlock,
            camera_tilt: false,
            share: false,
        }
    }

    /// A head seen by a camera turned 40 degrees and pitched 30, captured at `capture_ns`.
    fn seen(capture_ns: i64) -> Pose {
        let quat = headshot::quat::from_euler_yxz(40.0, 30.0, 0.0).inverse();
        Pose { x: 4.0, y: -9.0, z: 55.0, quat, capture_ns, ..Pose::ZERO }.with_euler_from_quat()
    }

    /// A session with its sender aimed at a socket here.
    fn sending(tuning: Tuning, kept: Kept) -> (UdpSocket, Sender, Mutex<Shared>) {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let shared = Mutex::new(Shared::new(tuning, None, kept));
        shared.lock().unwrap().state.sender = Some(sender.state());
        (receiver, sender, shared)
    }

    /// Gives `out` what the runtime makes of one frame, at `now_ns`.
    fn frame(out: &mut Tracked, publisher: &mut Publisher, seen: Option<&Pose>, now_ns: i64) -> Option<Pose> {
        let published = publisher.publish(seen, seen.map(|_| &UNSEEN), DEFAULT_FOV_DEG, now_ns);
        let status = Status { tracking: seen.is_some(), ..Status::default() };
        out.frame(&FrameReport {
            published: &published,
            read: true,
            tracking: seen.is_some(),
            status: &status,
            camera_hz: None,
            behind: false,
            late_frames: 0,
            late_poses: 0,
            camera_age_ms: 0.0,
            now_ns,
        });
        published.pose
    }

    /// `publisher` smoothing as `tuning` asks the runtime to.
    fn smooth(publisher: &mut Publisher, tuning: &Tuning) {
        for command in tuning.commands(None) {
            if let Command::Smoothing { filter, amount, headlock_moves, after_headlock, after_headlock_filter } = command {
                publisher.set_line_smoothing(&filter, amount, headlock_moves, after_headlock, after_headlock_filter.as_deref()).unwrap();
            }
        }
    }

    #[test]
    fn each_pose_goes_out_once_as_it_was_made() {
        let (receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, _path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::finding_fov();
        smooth(&mut publisher, &Tuning { engine: Engine::Off, ..tuning() });
        let mut buf = [0u8; 256];
        for (i, yaw) in [0.0, 0.0, 30.0, -15.0, -15.0].into_iter().enumerate() {
            let t = (1000 + i as i64 * 33) * MS;
            let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
            frame(&mut out, &mut publisher, Some(&raw), t);
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
            let sent_yaw = f64::from_le_bytes(buf[24..32].try_into().unwrap());
            assert!((sent_yaw - yaw).abs() < 1e-4, "frame {i}: requested {yaw}, UDP carried {sent_yaw}");
        }
        frame(&mut out, &mut publisher, None, 1200 * MS);
        receiver.set_nonblocking(true).unwrap();
        let after = receiver.recv(&mut buf);
        assert!(
            after.as_ref().is_err_and(|e| e.kind() == std::io::ErrorKind::WouldBlock),
            "a frame with no head sent {after:?}; each pose goes out once and a lost head sends nothing"
        );
    }

    /// A head off the centre on every axis, both ways across the two.
    fn off_centre(sign: f64, capture_ns: i64) -> Pose {
        let quat = headshot::quat::from_euler_yxz(sign * 21.3, sign * -7.9, sign * 3.1);
        Pose { x: sign * 1.7, y: sign * -2.9, z: sign * 6.3, quat, capture_ns, ..Pose::ZERO }.with_euler_from_quat()
    }

    #[test]
    fn with_no_response_set_each_pose_goes_out_bit_for_bit_as_the_runtime_made_it() {
        let (receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, _path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::finding_fov();
        smooth(&mut publisher, &tuning());
        let mut buf = [0u8; 256];
        for (i, sign) in [0.0, 1.0, -1.0, 0.4, -0.0, -2.5].into_iter().enumerate() {
            let t = (1000 + i as i64 * 33) * MS;
            let made = frame(&mut out, &mut publisher, Some(&off_centre(sign, t)), t).expect("a seen head is published");
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
            let as_made: Vec<u8> = [made.x, made.y, made.z, made.yaw, made.pitch, made.roll].iter().flat_map(|v| v.to_le_bytes()).collect();
            assert_eq!(&buf[..PACKET_SIZE], &as_made[..], "frame {i}: the packet is not the runtime's pose to the bit");
            let poses = shared.lock().unwrap().poses.expect("a sent pose is kept for the page");
            assert_eq!(poses.head, poses.sent);
        }
    }

    #[test]
    fn a_response_shapes_each_axis_of_what_is_sent_after_the_smoothing() {
        use headshot::response::{Axis, AxisResponse, Curve, Point};
        let (receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, _path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::finding_fov();
        smooth(&mut publisher, &Tuning { engine: Engine::Off, ..tuning() });
        let quicker = Curve::from_stored(false, &[Point { x: 30.0, y: 120.0 }], &[]).unwrap();
        let mut response = Response::default();
        *response.axis_mut(Axis::Yaw) = AxisResponse { sensitivity: 1.5, curve: quicker };
        *response.axis_mut(Axis::Z) = AxisResponse { sensitivity: 0.5, curve: Curve::default() };
        shared.lock().unwrap().response = response;
        let mut buf = [0u8; 256];
        for (i, sign) in [1.0, -1.0].into_iter().enumerate() {
            let t = (1000 + i as i64 * 33) * MS;
            let made = frame(&mut out, &mut publisher, Some(&off_centre(sign, t)), t).expect("a seen head is published");
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
            let sent: [f64; 6] = std::array::from_fn(|i| f64::from_le_bytes(buf[i * 8..i * 8 + 8].try_into().unwrap()));
            let yaw = quicker.respond(made.yaw) * 1.5;
            assert_eq!(sent, [made.x, made.y, made.z * 0.5, yaw, made.pitch, made.roll], "frame {i}");
            if sign > 0.0 {
                assert!(yaw > made.yaw * 1.5 + 10.0, "a turn of {} to the side with a point went out as {yaw}, not sped up", made.yaw);
            } else {
                assert_eq!(yaw, made.yaw * 1.5, "the even side only takes the sensitivity");
            }
            let poses = shared.lock().unwrap().poses.expect("a sent pose is kept for the page");
            assert_eq!((poses.head, poses.sent), (Axes::of(&made), Axes::of(&response.apply(&made))));
        }
        frame(&mut out, &mut publisher, None, 1200 * MS);
        assert_eq!(shared.lock().unwrap().poses, None, "a frame with no head leaves no pose to show");
    }

    /// What the runtime makes of a turn to 18 degrees, smoothed as `tuning` asks.
    fn turn(tuning: &Tuning) -> Vec<f64> {
        let mut publisher = Publisher::finding_fov();
        smooth(&mut publisher, tuning);
        let moving = Signals { motion: 0.03, flow: None, distance_cm: None };
        [0.0, 6.0, 12.0, 18.0, 18.0]
            .into_iter()
            .enumerate()
            .map(|(frame, yaw)| {
                let t = (1000 + frame as i64 * 33) * MS;
                let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
                publisher.publish(Some(&raw), Some(&moving), DEFAULT_FOV_DEG, t).pose.unwrap().yaw
            })
            .collect()
    }

    #[test]
    fn each_smoothing_setting_changes_what_the_runtime_sends() {
        for engine in [Engine::Off, Engine::Accela, Engine::OneEuro, Engine::Steady, Engine::Headlock] {
            turn(&Tuning { engine, ..tuning() });
        }
        assert!((turn(&Tuning { engine: Engine::Off, ..tuning() })[3] - 18.0).abs() < 1e-4);
        let knob = |knob| turn(&Tuning { engine: Engine::Accela, knob, ..tuning() });
        assert!(knob(1.0)[2] < knob(0.0)[2]);

        let with = |move_filter, move_amount| turn(&Tuning { engine: Engine::Headlock, move_filter, move_amount, ..tuning() });
        for move_filter in [MoveFilter::OneEuro, MoveFilter::Accela] {
            let sent = with(move_filter, 0.35);
            assert!(sent[3] < 17.0, "{move_filter:?} sent a turn to 18 degrees as {sent:?}, not smoothed");
        }
        assert_ne!(with(MoveFilter::OneEuro, 0.35), with(MoveFilter::Accela, 0.35));
        let (light, heavy) = (with(MoveFilter::OneEuro, 0.1), with(MoveFilter::OneEuro, 0.9));
        assert!(heavy[3] < light[3], "One Euro at 0.9 sent {heavy:?}, no further behind than at 0.1, {light:?}");
        let off = with(MoveFilter::Off, 0.35);
        assert!((off[3] - 18.0).abs() < 1e-4, "with no move filter a turn to 18 degrees was sent as {off:?}, not as read");
    }

    #[test]
    fn only_the_settings_that_changed_are_sent_to_a_running_session() {
        let sent = |from: &Tuning, to: &Tuning| -> Vec<String> { to.commands(Some(from)).iter().map(|c| format!("{c:?}")).collect() };
        let old = tuning();
        assert!(sent(&old, &Tuning { share: true, ..old }).is_empty());
        let asked = Tuning { fov_deg: Some(60.0), ..old };
        assert_eq!(sent(&old, &asked), ["Fov(60.0)"]);
        assert!(sent(&asked, &asked).is_empty());
        assert_eq!(sent(&asked, &old), ["FindFov"]);
        let tilt = Tuning { camera_tilt: true, ..old };
        assert_eq!(sent(&old, &tilt), ["CameraTilt(true)", "MeasureTilt"]);
        assert_eq!(sent(&tilt, &old), ["CameraTilt(false)"]);
        let smoother = sent(&old, &Tuning { knob: 1.0, ..old });
        assert!(smoother.len() == 1 && smoother[0].starts_with("Smoothing"), "{smoother:?}");
    }

    #[test]
    fn a_press_makes_the_next_pose_the_centre_and_tells_the_game() {
        let (receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, _path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::finding_fov();
        smooth(&mut publisher, &tuning());
        let mut buf = [0u8; 256];
        let mut t = 1000 * MS;
        for i in 0..6 {
            if i == 3 {
                // The face found again after twelve seconds away.
                t += 12_000 * MS;
            }
            frame(&mut out, &mut publisher, Some(&seen(t)), t);
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE, "frame {i} went out before the press, with no trailer");
            t += 33 * MS;
        }
        let burst = crate::broadcast::recenter_burst_packets(out.sender.pose_rate_hz().round() as u32);
        assert!(burst >= 10, "poses 33 ms apart sized the burst at {burst} packets, under the half second");
        publisher.recenter(t);
        t += 10 * MS;
        for i in 0..burst {
            frame(&mut out, &mut publisher, Some(&seen(t)), t);
            t += 33 * MS;
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE_WITH_TRAILER, "pose {i} of the burst carries the trailer");
            assert_eq!(&buf[48..52], b"HCAM");
            assert_eq!(buf[53], 1, "the recenter counter moved once");
            for v in buf[..PACKET_SIZE].chunks(8) {
                let v = f64::from_le_bytes(v.try_into().unwrap());
                assert!(v.abs() < 1e-3, "the centre's pose reads {v}, not zero");
            }
        }
        frame(&mut out, &mut publisher, Some(&seen(t)), t);
        assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE, "the burst ended");
    }

    #[test]
    fn the_state_shows_the_centre_a_missed_press_and_the_last_recenter() {
        let (_receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, _path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::finding_fov();
        let t0 = shared.lock().unwrap().started_ns;
        let state = || shared.lock().unwrap().state.clone();
        let press = |publisher: &mut Publisher, at: i64| {
            shared.lock().unwrap().pressed_ns = at;
            publisher.recenter(at);
        };

        press(&mut publisher, t0 + 1000 * MS);
        frame(&mut out, &mut publisher, None, t0 + 1000 * MS + PRESS_GIVE_UP_NS + MS);
        assert_eq!(state().recenter_missed, Some(1000));
        assert!(state().last_recenter.is_none() && !state().centred);
        assert_eq!(shared.lock().unwrap().kept.centre, None);

        press(&mut publisher, t0 + 4000 * MS);
        frame(&mut out, &mut publisher, Some(&seen(t0 + 4010 * MS)), t0 + 4020 * MS);
        assert_eq!(state().recenter_missed, None, "a recenter clears the missed press");
        assert_eq!(state().last_recenter.map(|r| r.at_ms), Some(4020));
        assert!(state().centred);
        let kept = shared.lock().unwrap().kept.clone();
        assert!(kept.centre.is_some());

        // The camera sends nothing, so the runtime says so without a frame.
        out.recenter_missed(t0 + 8000 * MS);
        assert_eq!(state().recenter_missed, Some(8000));
        assert_eq!(state().last_recenter.map(|r| r.at_ms), Some(4020), "a miss leaves the last recenter");
        assert!(state().centred, "a miss keeps the centre");
        shared.lock().unwrap().expire_missed(t0 + 12_900 * MS);
        assert_eq!(state().recenter_missed, Some(8000));
        shared.lock().unwrap().expire_missed(t0 + 13_000 * MS);
        assert_eq!(state().recenter_missed, None, "a missed press shows for five seconds");

        assert!(Shared::new(tuning(), None, kept).state.centred, "a session started from a kept centre has one");
        publisher.ask_fov(60.0);
        publisher.begin_frame();
        frame(&mut out, &mut publisher, None, t0 + 14_000 * MS);
        assert!(!state().centred, "a centre the runtime dropped is gone");
        assert_eq!(shared.lock().unwrap().kept.centre, None);
    }

    #[test]
    fn a_field_of_view_measured_is_shown_logged_once_and_kept() {
        let (_receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut shown = |fov_deg, source, measured_fov_deg| {
            out.fov(&FovState { fov_deg, source, measured_fov_deg });
            let s = shared.lock().unwrap();
            (s.state.fov_deg, s.state.fov_measured, s.kept.measured_fov_deg)
        };
        assert_eq!(shown(DEFAULT_FOV_DEG, FovSource::Default, None), (DEFAULT_FOV_DEG, false, None));
        assert_eq!(shown(85.0, FovSource::Measured, Some(85.0)), (85.0, true, Some(85.0)));
        assert_eq!(shown(60.0, FovSource::Asked, Some(85.0)), (60.0, false, Some(85.0)));
        assert_eq!(shown(85.0, FovSource::Measured, Some(85.0)), (85.0, true, Some(85.0)));
        assert_eq!(logged(&path), ["the camera's diagonal field of view is taken as 85 degrees, from its picture"]);
    }

    #[test]
    fn the_field_of_view_is_shown_before_the_models_have_loaded() {
        let kept = || Kept { centre: None, measured_fov_deg: Some(85.0) };
        let shown = |fov_deg, listed, kept| {
            let s = Shared::new(Tuning { fov_deg, ..tuning() }, listed, kept);
            (s.state.fov_deg, s.state.fov_measured)
        };
        assert_eq!(shown(Some(60.0), Some(75.0), kept()), (60.0, false));
        assert_eq!(shown(None, Some(75.0), kept()), (75.0, false));
        assert_eq!(shown(None, None, kept()), (85.0, true));
        assert_eq!(shown(None, None, Kept::default()), (DEFAULT_FOV_DEG, false));
    }

    /// A camera pitched 20 degrees down, as the tilt net reads it.
    fn pitched_down() -> CameraTilt {
        let p = 20f64.to_radians();
        CameraTilt { up: [0.0, -p.cos(), -p.sin()], roll_deg: 0.0, pitch_deg: -20.0, fov_deg: 75.0, roll_sd_deg: 1.0, pitch_sd_deg: 1.0, log_focal_sd: 0.1 }
    }

    #[test]
    fn a_measured_tilt_is_shown_and_logged_and_the_centre_levelled_by_it_is_kept() {
        let (_receiver, sender, shared) = sending(tuning(), Kept::default());
        let (_dir, path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        let mut publisher = Publisher::new(DEFAULT_FOV_DEG);
        publisher.recenter(1000 * MS);
        frame(&mut out, &mut publisher, Some(&seen(1010 * MS)), 1020 * MS);
        let taken = shared.lock().unwrap().kept.centre.clone();
        assert!(taken.is_some());

        out.camera_tilt_measuring();
        assert_eq!(shared.lock().unwrap().state.camera_tilt, Some(TiltState::Measuring));
        publisher.set_camera_tilt(Some(&pitched_down()));
        out.camera_tilt(&pitched_down());
        frame(&mut out, &mut publisher, Some(&seen(1040 * MS)), 1050 * MS);
        let s = shared.lock().unwrap();
        assert_eq!(s.state.camera_tilt, Some(TiltState::Measured { roll_deg: 0.0, pitch_deg: -20.0, fov_deg: 75.0 }));
        assert!(s.kept.centre.is_some() && s.kept.centre != taken, "the next session starts from the levelled centre");
        assert!(s.state.centred);
        assert_eq!(logged(&path), ["the camera's tilt: roll 0.0, pitch -20.0 (up is positive), diagonal field of view 75 degrees; the centre is levelled by it"]);
    }

    #[test]
    fn a_tilt_that_was_not_measured_leaves_the_centre_and_is_shown_and_logged() {
        let kept = Kept { centre: Some("a centre".into()), measured_fov_deg: None };
        let (_receiver, sender, shared) = sending(tuning(), kept.clone());
        let (_dir, path, log) = temp_log();
        let mut out = Tracked { shared: &shared, sender, log: &log, late: (0, 0) };
        out.camera_tilt_failed("the fit did not settle".into());
        let s = shared.lock().unwrap();
        assert_eq!(s.state.camera_tilt, Some(TiltState::Failed { reason: "the fit did not settle".into() }));
        assert!(s.state.centred);
        assert_eq!(s.kept, kept);
        assert_eq!(logged(&path), ["the camera's tilt was not measured, so the centre stays as it was: the fit did not settle"]);
    }

    #[test]
    fn a_camera_loop_that_panics_ends_the_session() {
        let (_dir, _path, log) = temp_log();
        let shared = Mutex::new(Shared::new(tuning(), None, Kept::default()));
        let panicked = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| on_grey(&shared, &log, |_| panic!("the camera's loop"))));
        assert!(panicked.is_err());
    }

    /// Runs a session on flat grey pictures until `step`, called before each, says to stop.
    fn on_grey(shared: &Mutex<Shared>, log: &Log, mut step: impl FnMut(&headshot_host::Session) -> bool) {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (tracker, inbox) = headshot_host::session();
        let handle = tracker.clone();
        let stop = AtomicBool::new(false);
        let started = Instant::now();
        let mut source = Recording(|luma: &mut Vec<u8>| {
            luma.clear();
            luma.resize(640 * 480, 128);
            stop.store(step(&handle), Ordering::Release);
            assert!(started.elapsed() < Duration::from_secs(180), "the session did not get there: {:?}", shared.lock().unwrap().state);
            std::thread::sleep(Duration::from_millis(5));
            Ok(Some(now_ns()))
        });
        track(&runtime_files(), 640, 480, "a camera", receiver.local_addr().unwrap(), shared, &stop, (tracker, inbox), &mut source, &mut no_share(), log).unwrap();
    }

    /// Measured or not: a flat grey picture has no tilt to find, so which it is says nothing.
    fn ended(tilt: &Option<TiltState>) -> bool {
        matches!(tilt, Some(TiltState::Measured { .. } | TiltState::Failed { .. }))
    }

    #[test]
    fn a_press_measures_the_tilt_again_and_so_does_turning_it_on() {
        let (_dir, _path, log) = temp_log();
        let shared = Mutex::new(Shared::new(Tuning { camera_tilt: true, ..tuning() }, None, Kept::default()));
        let mut stage = 0;
        on_grey(&shared, &log, |tracker| {
            let mut s = shared.lock().unwrap();
            let tilt = s.state.camera_tilt.clone();
            match stage {
                0 if ended(&tilt) => s.press(tracker),
                1 if tilt == Some(TiltState::Measuring) => {}
                2 if ended(&tilt) => s.tuning.camera_tilt = false,
                3 if tilt.is_none() => s.tuning.camera_tilt = true,
                4 if tilt == Some(TiltState::Measuring) => {}
                _ => return false,
            }
            stage += 1;
            stage == 5
        });
        assert_eq!(stage, 5);
    }

    #[test]
    fn turned_off_the_tilt_is_not_measured_by_a_press() {
        let (_dir, _path, log) = temp_log();
        let shared = Mutex::new(Shared::new(tuning(), None, Kept::default()));
        let mut pressed_at = None;
        on_grey(&shared, &log, |tracker| {
            let mut s = shared.lock().unwrap();
            assert_eq!(s.state.camera_tilt, None);
            if s.state.tracker.is_some() && pressed_at.is_none() {
                s.press(tracker);
                pressed_at = Some(Instant::now());
            }
            pressed_at.is_some_and(|at| at.elapsed() > Duration::from_secs(1))
        });
    }

    /// What a session on one frame of grey says of its field of view and centre, and keeps.
    fn first_frame(tuning: Tuning, kept: &Kept) -> (f64, bool, bool, Kept) {
        let (_dir, _path, log) = temp_log();
        let shared = Mutex::new(Shared::new(tuning, None, kept.clone()));
        on_grey(&shared, &log, |_| shared.lock().unwrap().state.tracker.is_some());
        let s = shared.into_inner().unwrap();
        (s.state.fov_deg, s.state.fov_measured, s.state.centred, s.kept)
    }

    #[test]
    fn a_session_starts_from_what_the_last_one_kept_unless_the_player_set_another_field_of_view() {
        let mut publisher = Publisher::new(85.0);
        publisher.recenter(1000 * MS);
        let centre = publisher.publish(Some(&seen(1010 * MS)), Some(&UNSEEN), 85.0, 1020 * MS).kept;
        assert!(centre.is_some());
        let kept = Kept { centre, measured_fov_deg: Some(85.0) };

        let (fov_deg, measured, centred, next) = first_frame(tuning(), &kept);
        assert_eq!((fov_deg, measured, centred, next.measured_fov_deg), (85.0, true, true, Some(85.0)));

        let (fov_deg, measured, centred, _) = first_frame(Tuning { fov_deg: Some(85.0), ..tuning() }, &kept);
        assert_eq!((fov_deg, measured, centred), (85.0, false, true));

        let (fov_deg, measured, centred, next) = first_frame(Tuning { fov_deg: Some(60.0), ..tuning() }, &kept);
        assert_eq!((fov_deg, measured, centred), (60.0, false, false));
        assert_eq!(next, Kept { centre: None, measured_fov_deg: Some(85.0) }, "what was measured outlasts the player's own");
    }

    #[test]
    fn a_tracker_that_cannot_start_ends_the_session_with_why() {
        let (_dir, _path, log) = temp_log();
        let models = tempfile::tempdir().unwrap();
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let shared = Mutex::new(Shared::new(tuning(), None, Kept::default()));
        let stop = AtomicBool::new(false);
        let mut source = Recording(|luma: &mut Vec<u8>| {
            luma.resize(640 * 480, 128);
            std::thread::sleep(Duration::from_millis(5));
            Ok(Some(now_ns()))
        });
        let files = Files { models: models.path().to_path_buf(), ..runtime_files() };
        let why = track(&files, 640, 480, "a camera", receiver.local_addr().unwrap(), &shared, &stop, headshot_host::session(), &mut source, &mut no_share(), &log).unwrap_err();
        assert!(why.text.contains(".onnx"), "{why}");
    }

    fn runtime_files() -> Files {
        let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        Files { onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }), models: crate_dir.join("../../headshot-runtime/models") }
    }

    fn no_share() -> Sharing {
        Sharing { share: Share::new(Arc::new(|_: &str| {})), fps: 30.0, asked: false }
    }

    /// A recording played into the session with nothing set, centred on its first second, and its
    /// camera's field of view measured meanwhile: as that lands, the centre stays the centre, and
    /// the head's depth from it, wherever the head is by then, is put on the new scale.
    #[test]
    #[ignore = "needs a recording of a head in view throughout: set HEADSTART_REPLAY_HCR, and build in release"]
    fn the_view_stays_put_as_the_field_of_view_is_found() {
        let clip = std::env::var("HEADSTART_REPLAY_HCR").expect("HEADSTART_REPLAY_HCR names a .hcr clip");
        let mut input = BufReader::with_capacity(1 << 20, std::fs::File::open(&clip).unwrap());
        let [_, count, w, h] = std::array::from_fn(|_| i32::from_be_bytes(read_be(&mut input)) as usize);
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_nonblocking(true).unwrap();
        // (Far from any webcam's, so that finding the clip's moves the depth by tens of centimetres.)
        let kept = Kept { centre: None, measured_fov_deg: Some(100.0) };
        let shared = Mutex::new(Shared::new(Tuning { camera_tilt: true, engine: Engine::Off, ..tuning() }, None, kept));
        let (tracker, inbox) = headshot_host::session();
        let handle = tracker.clone();
        let stop = AtomicBool::new(false);
        let (_dir, path, log) = temp_log();
        let started = Instant::now();
        let (mut index, mut first_ts, mut depths) = (0, None, Vec::new());
        let mut source = Recording(|luma: &mut Vec<u8>| {
            let mut buf = [0u8; 256];
            while receiver.recv(&mut buf).is_ok() {
                depths.push((shared.lock().unwrap().state.fov_deg, f64::from_le_bytes(buf[16..24].try_into().unwrap())));
            }
            let ts = i64::from_be_bytes(read_be(&mut input));
            let _focal: [u8; 8] = read_be(&mut input);
            luma.resize(w * h, 0);
            input.read_exact(luma).unwrap();
            index += 1;
            if index == 15 {
                shared.lock().unwrap().press(&handle);
            }
            if index == count {
                stop.store(true, Ordering::Release);
            }
            let since = Duration::from_nanos((ts - *first_ts.get_or_insert(ts)) as u64);
            if let Some(wait) = since.checked_sub(started.elapsed()) {
                std::thread::sleep(wait);
            }
            Ok(Some(now_ns()))
        });
        track(&runtime_files(), w, h, "a camera", receiver.local_addr().unwrap(), &shared, &stop, (tracker, inbox), &mut source, &mut no_share(), &log).unwrap();
        println!("{:?}", logged(&path));
        let lands = depths.windows(2).position(|d| d[0].0 != d[1].0).expect("poses came before the measurement and after");
        let around = &depths[lands - 3..(lands + 6).min(depths.len())];
        println!("depth sent as it landed, cm: {around:?}");
        let half_tan = |deg: f64| (deg.to_radians() / 2.0).tan();
        let rescaled = |(at, depth): (f64, f64), to: f64| depth * half_tan(at) / half_tan(to);
        assert!(around.windows(2).all(|d| (rescaled(d[0], d[1].0) - d[1].1).abs() < 5.0), "{around:?}");
    }

    /// A headcam-android recording played into the session loop at the pace it was
    /// captured, as a camera would hand it frames, with the sender aimed at a socket here.
    /// Runs the first 20 seconds (or the whole clip if shorter), with a recenter press three
    /// seconds in, so the clip needs a face in view then.
    #[test]
    #[ignore = "needs a recording: set HEADSTART_REPLAY_HCR"]
    fn a_recording_through_the_session_reaches_udp() {
        let clip = std::env::var("HEADSTART_REPLAY_HCR").expect("HEADSTART_REPLAY_HCR names a .hcr clip");
        let files = runtime_files();

        let mut input = BufReader::with_capacity(1 << 20, std::fs::File::open(&clip).unwrap());
        assert_eq!(i32::from_be_bytes(read_be(&mut input)), 0x48435231, "not an .hcr recording");
        let count = i32::from_be_bytes(read_be(&mut input)) as usize;
        let w = i32::from_be_bytes(read_be(&mut input)) as usize;
        let h = i32::from_be_bytes(read_be(&mut input)) as usize;

        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_millis(200))).unwrap();
        let target = receiver.local_addr().unwrap();
        let done = Arc::new(AtomicBool::new(false));
        let listener = {
            let done = done.clone();
            std::thread::spawn(move || {
                let mut got = Vec::new();
                let mut buf = [0u8; 256];
                while !done.load(Ordering::Acquire) {
                    if let Ok(n) = receiver.recv(&mut buf) {
                        got.push((Instant::now(), buf[..n].to_vec()));
                    }
                }
                got
            })
        };

        let shared = Mutex::new(Shared::new(tuning(), None, Kept::default()));
        let (tracker, inbox) = headshot_host::session();
        let handle = tracker.clone();
        let stop = AtomicBool::new(false);
        let (_log_dir, _, log) = temp_log();
        let started = Instant::now();
        let mut first_ts = None;
        let mut index = 0;
        let mut frames_read = 0;
        let mut pressed = None;
        track(&files, w, h, "a camera", target, &shared, &stop, (tracker, inbox), &mut Recording(|luma: &mut Vec<u8>| {
            let ts = i64::from_be_bytes(read_be(&mut input));
            let focal = f64::from_bits(u64::from_be_bytes(read_be(&mut input)));
            luma.resize(w * h, 0);
            input.read_exact(luma).unwrap();
            index += 1;
            let since = Duration::from_nanos((ts - *first_ts.get_or_insert(ts)) as u64);
            if index == count || since > Duration::from_secs(20) {
                stop.store(true, Ordering::Release);
            }
            // The phone's diagonal field of view, as the replay harness sets it.
            let diag = ((w * w + h * h) as f64).sqrt();
            shared.lock().unwrap().tuning.fov_deg = Some((2.0 * (diag / (2.0 * focal)).atan()).to_degrees());
            if let Some(wait) = since.checked_sub(started.elapsed()) {
                std::thread::sleep(wait);
            }
            if pressed.is_none() && since >= Duration::from_secs(3) {
                pressed = Some(Instant::now());
                shared.lock().unwrap().press(&handle);
            }
            frames_read += 1;
            Ok(Some(now_ns()))
        }), &mut no_share(), &log)
        .unwrap();
        // Let the last sends out before the listener stops.
        std::thread::sleep(Duration::from_millis(300));
        done.store(true, Ordering::Release);
        let got = listener.join().unwrap();

        let state = shared.lock().unwrap().state.clone();
        let tracker = state.tracker.expect("the tracker reported a status");
        println!(
            "{clip}: {frames_read} frames in {:.1} s, tracker {:.1} Hz, latency p50 {:.1} ms p95 {:.1} ms, {} datagrams, recenter {:?}",
            started.elapsed().as_secs_f64(),
            tracker.rate_hz,
            tracker.latency_p50_ms,
            tracker.latency_p95_ms,
            got.len(),
            state.last_recenter
        );
        assert!(!got.is_empty(), "nothing reached UDP");
        for (_, d) in &got {
            assert!(d.len() == PACKET_SIZE || d.len() == PACKET_SIZE_WITH_TRAILER, "a {}-byte datagram", d.len());
            for v in d[..PACKET_SIZE].chunks(8) {
                assert!(f64::from_le_bytes(v.try_into().unwrap()).is_finite(), "a datagram carries a value that is not finite");
            }
        }
        let pressed = pressed.expect("the clip ran three seconds, to the press");
        assert!(state.last_recenter.is_some(), "the press recentered");
        assert_eq!(state.recenter_missed, None);
        assert!(state.centred);
        let announced: Vec<_> = got.iter().filter(|(_, d)| d.len() == PACKET_SIZE_WITH_TRAILER && &d[48..52] == b"HCAM").map(|(at, _)| *at).collect();
        assert!(!announced.is_empty(), "no datagram announced the recenter");
        // A head held still before the press may have taken the first centre by itself.
        assert!(announced.iter().any(|&at| at > pressed), "the press was not announced");
        let sender = state.sender.expect("the sender reported a state");
        assert_eq!(sender.send_failures, 0, "{:?}", sender.last_error);
    }
}
