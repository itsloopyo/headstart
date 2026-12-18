// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! One webcam tracking session on a thread of its own: camera, tracker, recenter,
//! smoothing and the sender, in headcam-android's order (its ViewModel's
//! processTrackingData). The sender aims at a local UDP port, so a webcam pose goes
//! wherever an OpenTrack pose from any other tracker goes.

use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_camera::share::{self, Share};
use headstart_camera::tap::Tap;
use serde::{Deserialize, Serialize};

use headshot::calibration::{Calibration, Centre, Tick};
use headshot::camera_fov::{fov_from_measured, listed_fov, DEFAULT_FOV_DEG};
use headshot::camera_tilt::CameraTilt;
use headshot::headlock::Signals;
use headshot::output::{Smoothing, WEBCAM_SMOOTHING};
use headshot::pose::Pose;
use headshot::smoothing::Engine;
use headshot::tracker::{Frame, Status};
use headshot_ort::{now_ns, Files};

use crate::broadcast::{Sender, SenderState};
use crate::camera::{Camera, Exposure, Focus, Format, MfThread};
use crate::live::LiveTracker;
use crate::log::Log;
use crate::tilt::TiltWatch;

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
    fn smoothing(&self) -> Smoothing {
        // headshot runs no filter after Headlock at 0.
        let (after_engine, after_headlock) = match self.move_filter {
            MoveFilter::OneEuro => (Engine::OneEuro, self.move_amount),
            MoveFilter::Accela => (Engine::Accela, self.move_amount),
            MoveFilter::Off => (Engine::OneEuro, 0.0),
        };
        Smoothing { engine: self.engine, knob: self.knob, moves: self.moves, after_engine, after_headlock }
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
    /// When the session started, on [`now_ns`]'s clock.
    started_ns: i64,
    press: Option<i64>,
    /// Sharing that failed is to be tried again.
    share_again: bool,
    /// At `state.fov_deg`.
    centre: Option<Centre>,
    fov: CameraFov,
}

/// What a session hands the next one on its camera.
#[derive(Debug, Clone, Default)]
pub struct Kept {
    /// The centre in use and the field of view it is on.
    centre: Option<(Centre, f64)>,
    measured_fov_deg: Option<f64>,
}

/// What is known of the camera's field of view, beside what the player set.
#[derive(Debug, Clone, Copy, PartialEq)]
struct CameraFov {
    listed: Option<f64>,
    measured: Option<f64>,
}

impl CameraFov {
    fn at(&self, tuning: &Tuning) -> f64 {
        tuning.fov_deg.or(self.listed).or(self.measured).unwrap_or(DEFAULT_FOV_DEG)
    }

    fn is_measured(&self, tuning: &Tuning) -> bool {
        tuning.fov_deg.or(self.listed).is_none() && self.measured.is_some()
    }
}

impl Shared {
    /// On a camera whose maker lists `listed`, degrees, with what an earlier session on it kept. A
    /// centre of another field of view is moved to this session's, unless the player set it.
    fn new(tuning: Tuning, listed: Option<f64>, kept: Kept) -> Shared {
        let fov = CameraFov { listed, measured: kept.measured_fov_deg };
        let fov_deg = fov.at(&tuning);
        let centre = match kept.centre {
            Some((centre, at)) if at == fov_deg => Some(centre),
            Some((centre, at)) if tuning.fov_deg.is_none() => Some(centre.at_fov(at, fov_deg)),
            _ => None,
        };
        Shared {
            state: SessionState {
                running: true,
                camera: None,
                format: None,
                exposure: None,
                focus: None,
                tracker: None,
                sender: None,
                centred: centre.is_some(),
                last_recenter: None,
                recenter_missed: None,
                no_picture_s: None,
                fov_deg,
                fov_measured: fov.is_measured(&tuning),
                camera_tilt: None,
                share: share::State::Off,
                error: None,
            },
            preview: None,
            tuning,
            started_ns: now_ns(),
            press: None,
            share_again: false,
            centre,
            fov,
        }
    }

    fn kept(&self) -> Kept {
        Kept { centre: self.centre.clone().map(|c| (c, self.state.fov_deg)), measured_fov_deg: self.fov.measured }
    }

    /// The poses are read at `fov_deg` from now on, with the centre now `centre`, under `tuning`.
    fn at_fov(&mut self, fov_deg: f64, centre: Option<Centre>, tuning: &Tuning) {
        self.state.fov_deg = fov_deg;
        self.state.fov_measured = self.fov.is_measured(tuning);
        self.state.centred = centre.is_some();
        self.centre = centre;
    }

    /// The centre `calibration` holds now that the camera's up changed under it, at the same
    /// field of view.
    fn relevelled(&mut self, calibration: &Calibration) {
        self.centre = calibration.centre().cloned();
    }

    /// Puts what a pass of the loop did to the centre into the state, with `pressed_ns` the
    /// latest press handed to `calibration`.
    fn note(&mut self, tick: Tick, calibration: &Calibration, pressed_ns: i64, now_ns: i64) {
        let ms = |ns: i64| ((ns - self.started_ns) / 1_000_000) as u64;
        match tick {
            Tick::Nothing => {
                if self.state.recenter_missed.is_some_and(|at| ms(now_ns) >= at + MISSED_SHOWN_MS) {
                    self.state.recenter_missed = None;
                }
            }
            Tick::Recentered => {
                self.state.last_recenter = Some(Recentered { at_ms: ms(now_ns) });
                self.state.recenter_missed = None;
                self.state.centred = true;
                self.centre = calibration.centre().cloned();
            }
            Tick::Missed => self.state.recenter_missed = Some(ms(pressed_ns)),
        }
    }
}

pub struct Session {
    shared: Arc<Mutex<Shared>>,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl Session {
    /// `state_dir` holds the camera's own settings while the session has changed them.
    /// `kept` is what an earlier session on the same camera kept, if any. `ended` runs
    /// on the session's thread when the session ends without being dropped, as when its
    /// camera fails, after `state` reports it stopped. `log` gets what the camera reports
    /// besides pictures and how the session went.
    #[allow(clippy::too_many_arguments)]
    pub fn start(
        files: Files,
        state_dir: PathBuf,
        camera_id: String,
        target: SocketAddr,
        tuning: Tuning,
        kept: Kept,
        ended: Box<dyn FnOnce() + Send>,
        log: Log,
    ) -> Session {
        let shared = Arc::new(Mutex::new(Shared::new(tuning, listed_fov(&camera_id).map(|l| l.fov_deg), kept)));
        let stop = Arc::new(AtomicBool::new(false));
        let thread = {
            let (shared, stop) = (shared.clone(), stop.clone());
            std::thread::Builder::new()
                .name("webcam-session".into())
                .spawn(move || {
                    crate::priority::raise_current_thread();
                    let result = run(&files, &state_dir, &camera_id, target, &shared, &stop, &log);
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
        Session { shared, stop, thread: Some(thread) }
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
        self.shared.lock().unwrap().state.sender.as_ref().map(|s| s.local)
    }

    pub fn preview(&self) -> Option<Arc<Preview>> {
        self.shared.lock().unwrap().preview.clone()
    }

    pub fn set_tuning(&self, tuning: Tuning) {
        self.shared.lock().unwrap().tuning = tuning;
    }

    /// Makes the next tracked frame the centre, if one comes within
    /// [`headshot::calibration::PRESS_WINDOW_NS`]; otherwise the press is reported missed.
    pub fn recenter(&self) {
        self.shared.lock().unwrap().press = Some(now_ns());
    }

    /// Tries sharing the camera again, if it failed: what it lacked may be there now.
    pub fn share_again(&self) {
        self.shared.lock().unwrap().share_again = true;
    }

    /// What the next session on this camera starts from, which stays readable after the session
    /// has stopped.
    pub fn kept(&self) -> Kept {
        self.shared.lock().unwrap().kept()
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

fn run(files: &Files, state_dir: &Path, camera_id: &str, target: SocketAddr, shared: &Mutex<Shared>, stop: &AtomicBool, log: &Log) -> Result<(), Failure> {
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
    let tracked = track(files, w, h, target, shared, stop, &mut webcam, &mut sharing, log);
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

/// The session's loop over the `w` x `h` frames `source` hands it.
#[allow(clippy::too_many_arguments)]
fn track(files: &Files, w: usize, h: usize, target: SocketAddr, shared: &Mutex<Shared>, stop: &AtomicBool, source: &mut impl Source, sharing: &mut Sharing, log: &Log) -> Result<(), Failure> {
    // The field of view `centre` is on, and not the tuning's, which may have changed since the start.
    let (mut tuning, centre, mut fov, fov_deg) = {
        let s = shared.lock().unwrap();
        (s.tuning, s.centre.clone(), s.fov, s.state.fov_deg)
    };
    let mut live = LiveTracker::new(files, fov_deg).map_err(|e| e.to_string())?;
    let sender = Sender::start(target).map_err(|e| format!("opening the UDP sender to {target}: {e}"))?;
    // Published before the first pose goes out, so a reader can always tell this session's
    // poses from another tracker's.
    shared.lock().unwrap().state.sender = Some(sender.state());
    let mut output = Output::new(centre, &tuning, sender);
    // A kept centre may be levelled by an earlier session's measurement, and the camera may
    // have moved since: it reads as taken until this session has measured the tilt again.
    output.set_camera_up(None, shared);
    let mut tilt = if tuning.camera_tilt { watch_tilt(files, shared, log) } else { None };
    let mut fov_found = false;
    let mut pressed_ns = 0;
    let mut luma = Vec::new();
    let mut last_preview: Option<Instant> = None;
    let mut gap = Gap::new(Instant::now());

    while !stop.load(Ordering::Acquire) {
        let new_tuning = shared.lock().unwrap().tuning;
        if new_tuning != tuning {
            output.retune(&new_tuning);
            if new_tuning.camera_tilt != tuning.camera_tilt {
                if new_tuning.camera_tilt {
                    tilt = watch_tilt(files, shared, log);
                } else {
                    tilt = None;
                    output.set_camera_up(None, shared);
                    shared.lock().unwrap().state.camera_tilt = None;
                }
            }
            tuning = new_tuning;
            let mut s = shared.lock().unwrap();
            s.state.fov_measured = fov.is_measured(&tuning);
        }
        if fov.at(&tuning) != live.tracker.fov_deg() {
            live.tracker.set_fov(fov.at(&tuning));
            output.pose.restart();
            shared.lock().unwrap().at_fov(fov.at(&tuning), None, &tuning);
        }

        sharing.step(tuning.share, w, h, shared);
        live.tracker.set_registering(tuning.engine == Engine::Headlock);
        live.tracker.set_steadying(tuning.engine.steadies());
        let picture = source.read(&mut luma)?;
        let no_picture = gap.after_read(picture.is_some(), Instant::now, source, log)?;
        log.check()?;
        let mut preview = None;
        let mut tracked = None;
        if let Some(capture_ns) = picture {
            // Before the frame is read, so its pose is at the field of view found, as the centre is.
            if let Some(result) = tilt.as_mut().and_then(|t| t.frame(&luma, w, h, now_ns())) {
                tilt = None;
                let found = first_fov(&mut fov_found, &result);
                output.tilt_measured(result, shared, log);
                if found.is_some() {
                    fov.measured = found;
                    output.fov_found(live.tracker.fov_deg(), fov, &tuning, shared, log);
                    live.tracker.set_fov(fov.at(&tuning));
                }
            }
            let frame = Frame { luma: &luma, width: w, height: h, capture_ns };
            tracked = live.process(&frame).map_err(|e| e.to_string())?;
            let now = Instant::now();
            if last_preview.is_none_or(|t| now - t >= PREVIEW_INTERVAL) {
                last_preview = Some(now);
                preview = Some(Arc::new(downscale(&luma, w, h)));
            }
        }
        // Taken after the tracker, so a press made while it worked can take this frame.
        let press = shared.lock().unwrap().press.take();
        if let Some(at) = press {
            pressed_ns = at;
            output.pose.calibration.press(at);
            if tuning.camera_tilt {
                tilt = measure_tilt_again(tilt, files, shared, log);
            }
        }
        let now = now_ns();
        let signals = tracked.map(|_| live.tracker.signals());
        let tick = output.step(tracked.as_ref(), signals.as_ref(), now);
        let mut controls = None;
        if picture.is_some() {
            controls = source.after_frame(&luma, live.tracker.tracking())?;
        }

        let mut s = shared.lock().unwrap();
        s.state.no_picture_s = no_picture.map(|d| d.as_secs_f64());
        if picture.is_some() {
            if let Some((exposure, focus)) = controls {
                s.state.exposure = Some(exposure);
                s.state.focus = Some(focus);
            }
            s.state.tracker = Some(live.tracker.status());
            output.sender.refresh(s.state.sender.as_mut().expect("the sender's state is published before the loop"));
        }
        s.note(tick, &output.pose.calibration, pressed_ns, now);
        if preview.is_some() {
            s.preview = preview;
        }
    }
    Ok(())
}

/// Starts measuring the camera's tilt. A failure is logged and shown, and tracking goes on with
/// the centre as it was.
fn watch_tilt(files: &Files, shared: &Mutex<Shared>, log: &Log) -> Option<TiltWatch> {
    let (watch, state) = match TiltWatch::start(files.clone()) {
        Ok(watch) => (Some(watch), TiltState::Measuring),
        Err(reason) => (None, tilt_failed(reason, log)),
    };
    shared.lock().unwrap().state.camera_tilt = Some(state);
    watch
}

/// At a press: the camera may have been moved since its tilt was measured. The centre stays
/// levelled as it is until the new measurement is in.
fn measure_tilt_again(tilt: Option<TiltWatch>, files: &Files, shared: &Mutex<Shared>, log: &Log) -> Option<TiltWatch> {
    match tilt {
        Some(mut measuring) => {
            measuring.restart();
            Some(measuring)
        }
        None => watch_tilt(files, shared, log),
    }
}

/// The field of view from the session's first measurement that worked, else None. Moving the camera
/// does not change its field of view, and each measurement differs a little, which would shift the
/// depth at every press.
fn first_fov(found: &mut bool, result: &Result<CameraTilt, String>) -> Option<f64> {
    let tilt = result.as_ref().ok().filter(|_| !*found)?;
    *found = true;
    Some(fov_from_measured(tilt))
}

fn tilt_failed(reason: String, log: &Log) -> TiltState {
    log.line(format_args!("the camera's tilt was not measured, so the centre stays as it was: {reason}"));
    TiltState::Failed { reason }
}

/// The tracked pose made ready to send ([`headshot::output::Output`]) and the sender it goes
/// out on.
struct Output {
    pose: headshot::output::Output,
    sender: Sender,
}

impl Output {
    fn new(centre: Option<Centre>, tuning: &Tuning, sender: Sender) -> Output {
        let pose = headshot::output::Output::with(centre, &tuning.smoothing()).expect("a move filter is one Headlock can run");
        Output { pose, sender }
    }

    /// Takes up `tuning`'s smoothing.
    fn retune(&mut self, tuning: &Tuning) {
        let s = tuning.smoothing();
        self.pose.set_smoothing(s.engine, s.after_engine, s.knob, s.moves, s.after_headlock).expect("a move filter is one Headlock can run");
    }

    /// The camera's up in the tracker's raw frame, or None for a camera taken as level. A
    /// centre it changes is the one the session keeps, and the filters start again from it, as
    /// at a centre taken.
    fn set_camera_up(&mut self, up: Option<[f64; 3]>, shared: &Mutex<Shared>) {
        if self.pose.calibration.set_camera_up(up) {
            self.pose.restart_filters();
            shared.lock().unwrap().relevelled(&self.pose.calibration);
        }
    }

    /// What is known of the camera's field of view is now `fov`: the centre is moved to it, and the
    /// filters start again, where it is another than the poses are read at.
    fn fov_found(&mut self, from_deg: f64, fov: CameraFov, tuning: &Tuning, shared: &Mutex<Shared>, log: &Log) {
        let to_deg = fov.at(tuning);
        if to_deg != from_deg {
            self.pose.calibration.move_to_fov(from_deg, to_deg);
            self.pose.restart_filters();
            log.line(format_args!("the camera's diagonal field of view is taken as {to_deg:.0} degrees, from its picture"));
        }
        let mut s = shared.lock().unwrap();
        s.fov = fov;
        s.at_fov(to_deg, self.pose.calibration.centre().cloned(), tuning);
    }

    /// What came of measuring the camera's tilt: the centre levelled by it, or why not.
    fn tilt_measured(&mut self, result: Result<CameraTilt, String>, shared: &Mutex<Shared>, log: &Log) {
        let state = match result {
            Ok(tilt) => {
                self.set_camera_up(Some(tilt.up_in_tracker()), shared);
                log.line(format_args!(
                    "the camera's tilt: roll {:.1}, pitch {:.1} (up is positive), diagonal field of view {:.0} degrees; the centre is levelled by it",
                    tilt.roll_deg, tilt.pitch_deg, tilt.fov_deg
                ));
                TiltState::Measured { roll_deg: tilt.roll_deg, pitch_deg: tilt.pitch_deg, fov_deg: tilt.fov_deg }
            }
            Err(reason) => tilt_failed(reason, log),
        };
        shared.lock().unwrap().state.camera_tilt = Some(state);
    }

    /// One pass of the loop at `now_ns`, with the tracker's pose if the frame was tracked and
    /// what the tracker saw of the face's motion on it.
    fn step(&mut self, tracked: Option<&Pose>, signals: Option<&Signals>, now_ns: i64) -> Tick {
        let (tick, pose) = self.pose.step(tracked, signals, now_ns);
        if tick == Tick::Recentered {
            self.sender.signal_recenter(now_ns);
        }
        if let Some(pose) = pose {
            self.sender.send(&pose, now_ns);
        }
        tick
    }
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
            engine: Engine::default(),
            moves: 0.0,
            move_filter: MoveFilter::webcam_default(),
            move_amount: WEBCAM_SMOOTHING.after_headlock,
            camera_tilt: false,
            share: false,
        }
    }

    fn kept_at(centre: Option<Centre>, fov_deg: f64) -> Kept {
        Kept { centre: centre.map(|c| (c, fov_deg)), measured_fov_deg: None }
    }

    /// A head seen by a camera turned 40 degrees and pitched 30, captured at `capture_ns`.
    fn seen(capture_ns: i64) -> Pose {
        let quat = headshot::quat::from_euler_yxz(40.0, 30.0, 0.0).inverse();
        Pose { x: 4.0, y: -9.0, z: 55.0, quat, capture_ns, ..Pose::ZERO }.with_euler_from_quat()
    }

    #[test]
    fn each_pose_goes_out_once_as_it_was_made() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut output = Output::new(None, &Tuning { engine: Engine::Off, ..tuning() }, sender);
        let mut buf = [0u8; 256];
        for (frame, yaw) in [0.0, 0.0, 30.0, -15.0, -15.0].into_iter().enumerate() {
            let t = (1000 + frame as i64 * 33) * MS;
            let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
            output.step(Some(&raw), Some(&UNSEEN), t);
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
            let sent_yaw = f64::from_le_bytes(buf[24..32].try_into().unwrap());
            assert!((sent_yaw - yaw).abs() < 1e-4, "frame {frame}: requested {yaw}, UDP carried {sent_yaw}");
        }
        output.step(None, None, 1200 * MS);
        receiver.set_nonblocking(true).unwrap();
        let after = receiver.recv(&mut buf);
        assert!(
            after.as_ref().is_err_and(|e| e.kind() == std::io::ErrorKind::WouldBlock),
            "a frame with no head sent {after:?}; each pose goes out once and a lost head sends nothing"
        );
    }

    fn sent_yaw(receiver: &UdpSocket) -> f64 {
        let mut buf = [0u8; 256];
        assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
        f64::from_le_bytes(buf[24..32].try_into().unwrap())
    }

    #[test]
    fn headlock_sends_a_turn_the_picture_shows_smoothed_and_never_past_the_head() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut output = Output::new(None, &Tuning { engine: Engine::Headlock, ..tuning() }, sender);
        let moving = Signals { motion: 0.03, flow: None, distance_cm: None };
        let mut last = 0.0;
        for (frame, yaw) in [0.0, 6.0, 12.0, 18.0, 18.0, 18.0, 18.0, 18.0, 18.0, 18.0].into_iter().enumerate() {
            let t = (1000 + frame as i64 * 33) * MS;
            let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
            output.step(Some(&raw), Some(&moving), t);
            let sent = sent_yaw(&receiver);
            if frame == 0 {
                assert!((sent - yaw).abs() < 1e-4, "the first pose went out as {sent}, not as read ({yaw})");
            } else if frame == 3 {
                // Headlock alone sends 18 here; the filter after it is still on its way.
                assert!(sent < 17.0 && sent > last, "frame 3: the head at {yaw} was sent as {sent} after {last}, not smoothed");
            } else {
                assert!(sent >= last - 1e-9 && sent <= yaw + 1e-4, "frame {frame}: the head turned to {yaw}, UDP carried {sent} after {last}");
            }
            last = sent;
        }
        // The filter after Headlock (WEBCAM_SMOOTHING's) is still a little short of a stopped turn six
        // frames on.
        assert!(last > 15.5, "a turn that stopped at 18 degrees was sent as {last} six frames on");
    }

    /// What goes out for a turn to 18 degrees, with `before` the tuning a session opened with and
    /// `after` the one it was given before the first frame.
    fn turn_sent(before: &Tuning, after: &Tuning) -> Vec<f64> {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut output = Output::new(None, before, sender);
        output.retune(after);
        let moving = Signals { motion: 0.03, flow: None, distance_cm: None };
        [0.0, 6.0, 12.0, 18.0, 18.0]
            .into_iter()
            .enumerate()
            .map(|(frame, yaw)| {
                let t = (1000 + frame as i64 * 33) * MS;
                let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
                output.step(Some(&raw), Some(&moving), t);
                sent_yaw(&receiver)
            })
            .collect()
    }

    #[test]
    fn headlock_smooths_a_turn_with_the_move_filter_and_amount_picked() {
        let with = |move_filter, move_amount| Tuning { engine: Engine::Headlock, move_filter, move_amount, ..tuning() };
        let one_euro = with(MoveFilter::OneEuro, 0.35);
        let off = with(MoveFilter::Off, 0.35);
        for (tuning, name) in [(&one_euro, "One Euro"), (&with(MoveFilter::Accela, 0.35), "Accela")] {
            let sent = turn_sent(&off, tuning);
            assert!(sent[3] < 17.0, "{name} sent a turn to 18 degrees as {sent:?}, not smoothed");
            assert_eq!(sent, turn_sent(tuning, tuning), "{name} picked while a session runs is not {name} from its start");
        }
        assert_ne!(turn_sent(&one_euro, &one_euro), turn_sent(&one_euro, &with(MoveFilter::Accela, 0.35)));
        let (light, heavy) = (turn_sent(&one_euro, &with(MoveFilter::OneEuro, 0.1)), turn_sent(&one_euro, &with(MoveFilter::OneEuro, 0.9)));
        assert!(heavy[3] < light[3], "One Euro at 0.9 sent {heavy:?}, no further behind than at 0.1, {light:?}");
        let sent = turn_sent(&one_euro, &off);
        assert!((sent[3] - 18.0).abs() < 1e-4, "with no move filter a turn to 18 degrees was sent as {sent:?}, not as read");
    }

    #[test]
    fn headlock_sends_a_head_found_again_where_it_is() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut output = Output::new(None, &Tuning { engine: Engine::Headlock, ..tuning() }, sender);
        let moving = Signals { motion: 0.03, flow: None, distance_cm: None };
        for (frame, yaw) in [(0, 0.0), (1, 2.0), (2, 4.0), (3, 6.0), (33, 36.0)] {
            let t = (1000 + frame * 33) * MS;
            let raw = Pose { quat: headshot::quat::from_euler_yxz(yaw, 0.0, 0.0), capture_ns: t, ..Pose::ZERO }.with_euler_from_quat();
            output.step(Some(&raw), Some(&moving), t);
            let sent = sent_yaw(&receiver);
            if frame == 33 {
                assert!((sent - yaw).abs() < 1e-4, "a head found again a second on at {yaw} was sent as {sent}, glided to rather than shown");
            }
        }
    }

    #[test]
    fn a_press_makes_the_next_pose_the_centre_and_tells_the_game() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut output = Output::new(None, &Tuning { engine: Engine::Accela, ..tuning() }, sender);
        let mut buf = [0u8; 256];
        let mut t = 1000 * MS;
        for i in 0..6 {
            if i == 3 {
                // The face found again after twelve seconds away.
                t += 12_000 * MS;
            }
            assert_eq!(output.step(Some(&seen(t)), Some(&UNSEEN), t), Tick::Nothing, "frame {i} recentered with no press and no still hold");
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE, "frame {i} went out before the press, with no trailer");
            t += 33 * MS;
        }
        let burst = crate::broadcast::recenter_burst_packets(output.sender.pose_rate_hz().round() as u32);
        assert!(burst >= 10, "poses 33 ms apart sized the burst at {burst} packets, under the half second");
        output.pose.calibration.press(t);
        assert_eq!(output.step(Some(&seen(t + 10 * MS)), Some(&UNSEEN), t + 20 * MS), Tick::Recentered);
        for i in 0..burst {
            if i > 0 {
                t += 33 * MS;
                assert_eq!(output.step(Some(&seen(t)), Some(&UNSEEN), t), Tick::Nothing);
            }
            assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE_WITH_TRAILER, "pose {i} of the burst carries the trailer");
            assert_eq!(&buf[48..52], b"HCAM");
            assert_eq!(buf[53], 1, "the recenter counter moved once");
            for v in buf[..PACKET_SIZE].chunks(8) {
                let v = f64::from_le_bytes(v.try_into().unwrap());
                assert!(v.abs() < 1e-3, "the centre's pose reads {v}, not zero");
            }
        }
        t += 33 * MS;
        output.step(Some(&seen(t)), Some(&UNSEEN), t);
        assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE, "the burst ended");
    }

    #[test]
    fn the_state_shows_the_centre_a_missed_press_and_the_last_recenter() {
        let mut s = Shared::new(tuning(), None, Kept::default());
        assert!(!s.state.centred);
        let t0 = s.started_ns;
        let mut c = Calibration::new(None);

        // A press with no tracked frame counts as missed once the tracker gives up on it.
        let missed_at = t0 + 1000 * MS + PRESS_GIVE_UP_NS + MS;
        c.press(t0 + 1000 * MS);
        let tick = c.tick(None, missed_at);
        assert_eq!(tick, Tick::Missed);
        s.note(tick, &c, t0 + 1000 * MS, missed_at);
        assert_eq!(s.state.recenter_missed, Some(1000));
        assert!(s.state.last_recenter.is_none());
        assert!(!s.state.centred);
        assert_eq!(s.centre, None);

        c.press(t0 + 4000 * MS);
        let tick = c.tick(Some(&seen(t0 + 4010 * MS)), t0 + 4020 * MS);
        assert_eq!(tick, Tick::Recentered);
        s.note(tick, &c, t0 + 4000 * MS, t0 + 4020 * MS);
        assert_eq!(s.state.recenter_missed, None, "a recenter clears the missed press");
        assert_eq!(s.state.last_recenter.as_ref().map(|r| r.at_ms), Some(4020));
        assert!(s.state.centred);
        assert!(s.centre.is_some());
        assert_eq!(s.centre.as_ref(), c.centre());

        let missed_at = t0 + 5000 * MS + PRESS_GIVE_UP_NS + MS;
        c.press(t0 + 5000 * MS);
        let tick = c.tick(None, missed_at);
        s.note(tick, &c, t0 + 5000 * MS, missed_at);
        assert_eq!(s.state.recenter_missed, Some(5000));
        assert_eq!(s.state.last_recenter.as_ref().map(|r| r.at_ms), Some(4020), "a miss leaves the last recenter");
        assert!(s.state.centred, "a miss keeps the centre");
        s.note(Tick::Nothing, &c, t0 + 5000 * MS, t0 + 9900 * MS);
        assert_eq!(s.state.recenter_missed, Some(5000));
        s.note(Tick::Nothing, &c, t0 + 5000 * MS, t0 + 10000 * MS);
        assert_eq!(s.state.recenter_missed, None, "a missed press shows for five seconds");

        let next = Shared::new(tuning(), None, s.kept());
        assert!(next.state.centred, "a session started from a kept centre has one");
        assert_eq!(next.centre, s.centre);
        assert!(!Shared::new(tuning(), None, Kept::default()).state.centred);

        let mut changed = Shared::new(tuning(), None, s.kept());
        changed.at_fov(60.0, None, &tuning());
        assert!(!changed.state.centred);
        assert_eq!(changed.centre, None);
    }

    /// A camera pitched `pitch_deg` (down is negative) with no roll, as the tilt net reads it.
    fn pitched(pitch_deg: f64) -> CameraTilt {
        let p = pitch_deg.to_radians();
        CameraTilt { up: [0.0, -p.cos(), p.sin()], roll_deg: 0.0, pitch_deg, fov_deg: 75.0, roll_sd_deg: 1.0, pitch_sd_deg: 1.0, log_focal_sd: 0.1 }
    }

    /// An output and the session's state, both with the centre taken on [`seen`].
    fn centred(receiver: &UdpSocket) -> (Output, Mutex<Shared>) {
        let mut c = Calibration::new(None);
        c.press(1000 * MS);
        assert_eq!(c.tick(Some(&seen(1000 * MS)), 1010 * MS), Tick::Recentered);
        let centre = c.centre().cloned();
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        (Output::new(centre.clone(), &tuning(), sender), Mutex::new(Shared::new(tuning(), None, kept_at(centre, DEFAULT_FOV_DEG))))
    }

    #[test]
    fn a_measured_tilt_levels_the_centre_the_session_keeps_and_shows_it() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (mut output, shared) = centred(&receiver);
        let (_dir, path, log) = temp_log();
        let tilt = pitched(-20.0);
        output.tilt_measured(Ok(tilt), &shared, &log);
        let s = shared.lock().unwrap();
        let kept = s.centre.as_ref().expect("the session keeps its centre");
        assert!(kept.is_level(), "the centre the session keeps is levelled");
        assert_eq!(Some(kept), output.pose.calibration.centre());
        assert_eq!(output.pose.calibration.camera_up(), Some(tilt.up_in_tracker()));
        assert_eq!(s.state.camera_tilt, Some(TiltState::Measured { roll_deg: 0.0, pitch_deg: -20.0, fov_deg: 75.0 }));
        assert_eq!(
            logged(&path),
            ["the camera's tilt: roll 0.0, pitch -20.0 (up is positive), diagonal field of view 75 degrees; the centre is levelled by it"]
        );
    }

    #[test]
    fn a_field_of_view_found_moves_the_centre_and_one_the_player_set_stands() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (mut output, shared) = centred(&receiver);
        let (_dir, path, log) = temp_log();
        let before = shared.lock().unwrap().centre.clone().unwrap();
        let found = CameraFov { listed: None, measured: Some(85.0) };
        output.fov_found(DEFAULT_FOV_DEG, found, &tuning(), &shared, &log);
        let at_85 = before.at_fov(DEFAULT_FOV_DEG, 85.0);
        {
            let s = shared.lock().unwrap();
            assert_eq!(s.centre, Some(at_85.clone()));
            assert_eq!((s.state.fov_deg, s.state.fov_measured, s.state.centred), (85.0, true, true));
            let next = Shared::new(tuning(), None, s.kept());
            assert_eq!((next.centre, next.state.fov_deg), (Some(at_85.clone()), 85.0), "the next session starts from what this one measured");
        }
        assert_eq!(logged(&path), ["the camera's diagonal field of view is taken as 85 degrees, from its picture"]);
        // Measured the same again, nothing moves.
        output.fov_found(85.0, found, &tuning(), &shared, &log);
        assert_eq!((shared.lock().unwrap().centre.clone(), logged(&path).len()), (Some(at_85), 1));

        let asked = Tuning { fov_deg: Some(60.0), ..tuning() };
        for (tuning, listed, measured, at, shown_measured) in [
            (tuning(), None, None, DEFAULT_FOV_DEG, false),
            (tuning(), None, Some(85.0), 85.0, true),
            (tuning(), Some(75.0), Some(85.0), 75.0, false),
            (asked, Some(75.0), Some(85.0), 60.0, false),
        ] {
            let fov = CameraFov { listed, measured };
            assert_eq!((fov.at(&tuning), fov.is_measured(&tuning)), (at, shown_measured));
        }
    }

    #[test]
    fn a_kept_centre_is_moved_to_the_sessions_field_of_view_and_dropped_for_one_the_player_set() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (_, shared) = centred(&receiver);
        let centre = shared.lock().unwrap().centre.clone().unwrap();
        let kept = || kept_at(Some(centre.clone()), 85.0);
        assert_eq!(Shared::new(tuning(), None, kept()).centre, Some(centre.at_fov(85.0, DEFAULT_FOV_DEG)));
        assert_eq!(Shared::new(tuning(), Some(85.0), kept()).centre, Some(centre.clone()));
        let asked = |fov_deg| Tuning { fov_deg: Some(fov_deg), ..tuning() };
        assert_eq!(Shared::new(asked(85.0), None, kept()).centre, Some(centre.clone()));
        assert!(!Shared::new(asked(60.0), None, kept()).state.centred);
    }

    #[test]
    fn a_kept_levelled_centre_reads_as_taken_until_this_session_measures_the_tilt() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (mut output, shared) = centred(&receiver);
        let (_dir, _path, log) = temp_log();
        let taken = shared.lock().unwrap().centre.clone().unwrap();
        output.tilt_measured(Ok(pitched(-20.0)), &shared, &log);
        let levelled = shared.lock().unwrap().centre.clone().unwrap();

        // The next session on the camera starts from the kept, levelled centre.
        let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        let mut next = Output::new(Some(levelled.clone()), &tuning(), sender);
        let next_shared = Mutex::new(Shared::new(tuning(), None, kept_at(Some(levelled), DEFAULT_FOV_DEG)));
        next.set_camera_up(None, &next_shared);
        assert_eq!(next_shared.lock().unwrap().centre.as_ref(), Some(&taken), "unlevelled, the centre is the one taken");
        assert_eq!(next.pose.calibration.centre(), Some(&taken));
        next.tilt_measured(Ok(pitched(-20.0)), &next_shared, &log);
        assert!(next_shared.lock().unwrap().centre.as_ref().unwrap().is_level(), "measured again, it is levelled again");
    }

    #[test]
    fn a_tilt_that_was_not_measured_leaves_the_centre_and_is_shown_and_logged() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (mut output, shared) = centred(&receiver);
        let (_dir, path, log) = temp_log();
        let before = shared.lock().unwrap().centre.clone();
        output.tilt_measured(Err("the fit did not settle".into()), &shared, &log);
        let s = shared.lock().unwrap();
        assert_eq!(s.centre, before);
        assert!(!s.centre.as_ref().unwrap().is_level());
        assert_eq!(output.pose.calibration.camera_up(), None);
        assert_eq!(s.state.camera_tilt, Some(TiltState::Failed { reason: "the fit did not settle".into() }));
        assert_eq!(logged(&path), ["the camera's tilt was not measured, so the centre stays as it was: the fit did not settle"]);
    }

    #[test]
    fn only_the_first_tilt_measured_gives_the_field_of_view() {
        let mut found = false;
        assert_eq!(first_fov(&mut found, &Err("the fit did not settle".into())), None);
        assert_eq!(first_fov(&mut found, &Ok(pitched(-20.0))), Some(fov_from_measured(&pitched(-20.0))));
        assert_eq!(first_fov(&mut found, &Ok(CameraTilt { fov_deg: 60.0, ..pitched(5.0) })), None);
    }

    #[test]
    fn a_press_measures_the_tilt_again_unless_that_is_turned_off() {
        for camera_tilt in [true, false] {
            let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
            let shared = Mutex::new(Shared::new(Tuning { camera_tilt, ..tuning() }, None, kept_at(None, DEFAULT_FOV_DEG)));
            let stop = AtomicBool::new(false);
            let (_dir, _path, log) = temp_log();
            let started = Instant::now();
            let mut pressed = false;
            let mut again = false;
            // (No net gets a tilt from a flat grey picture's fit, so each measuring ends in a result of some kind.)
            let mut source = Recording(|luma: &mut Vec<u8>| {
                luma.clear();
                luma.resize(640 * 480, 128);
                let tilt = shared.lock().unwrap().state.camera_tilt.clone();
                let ended = matches!(tilt, Some(TiltState::Measured { .. } | TiltState::Failed { .. }));
                if !pressed && (ended || !camera_tilt) {
                    shared.lock().unwrap().press = Some(now_ns());
                    pressed = true;
                } else if pressed {
                    again |= matches!(tilt, Some(TiltState::Measuring));
                    if again || (!camera_tilt && shared.lock().unwrap().press.is_none()) {
                        stop.store(true, Ordering::Release);
                    }
                }
                assert!(started.elapsed() < Duration::from_secs(60), "the tilt was not measured again: {tilt:?}");
                std::thread::sleep(Duration::from_millis(5));
                Ok(Some(now_ns()))
            });
            track(&runtime_files(), 640, 480, receiver.local_addr().unwrap(), &shared, &stop, &mut source, &mut no_share(), &log).unwrap();
            assert_eq!(again, camera_tilt);
        }
    }

    fn runtime_files() -> Files {
        let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        Files { onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }), models: crate_dir.join("../../headshot-runtime/models") }
    }

    fn no_share() -> Sharing {
        Sharing { share: Share::new(Arc::new(|_: &str| {})), fps: 30.0, asked: false }
    }

    #[test]
    fn a_field_of_view_set_while_the_camera_opens_drops_a_centre_of_another() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let (_, shared) = centred(&receiver);
        let (_dir, _path, log) = temp_log();
        shared.lock().unwrap().tuning.fov_deg = Some(60.0);
        let stop = AtomicBool::new(false);
        let mut source = Recording(|_: &mut Vec<u8>| {
            stop.store(true, Ordering::Release);
            Ok(None)
        });
        track(&runtime_files(), 64, 48, receiver.local_addr().unwrap(), &shared, &stop, &mut source, &mut no_share(), &log).unwrap();
        let s = shared.lock().unwrap();
        assert_eq!((s.centre.clone(), s.state.centred, s.state.fov_deg), (None, false, 60.0));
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
                shared.lock().unwrap().press = Some(now_ns());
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
        track(&runtime_files(), w, h, receiver.local_addr().unwrap(), &shared, &stop, &mut source, &mut no_share(), &log).unwrap();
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
        let stop = AtomicBool::new(false);
        let (_log_dir, _, log) = temp_log();
        let started = Instant::now();
        let mut first_ts = None;
        let mut index = 0;
        let mut frames_read = 0;
        let mut pressed = None;
        track(&files, w, h, target, &shared, &stop, &mut Recording(|luma: &mut Vec<u8>| {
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
                shared.lock().unwrap().press = Some(now_ns());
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
