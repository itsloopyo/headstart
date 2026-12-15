// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The webcam on Linux: headshot-runtime's capture (headshot-v4l2), with the exposure and focus
//! rules camera.rs has on Windows, and the same record of the settings to put back.

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};

pub use headshot::camera::Format;
use headshot_v4l2::{v4l2, Camera as Device, Read};
use headstart_camera::{share::Frame, tap::Tap};
use serde::Serialize;

use crate::exposure::{self, Controller, DarkAuto, Setting, Step};
use crate::focus::{self, Act};
use crate::log::Log;
use crate::restore::{self, Control, Journal, Saved};
use crate::session::Problem;

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error(transparent)]
    Device(#[from] headshot_v4l2::Error),
    #[error("the camera's settings record: {0}")]
    Restore(#[from] restore::Error),
    #[error("putting back what an earlier session left on the camera, recorded in {path} (delete it to open the camera as it is now): {source}")]
    LeftBehind { path: PathBuf, source: Box<Error> },
    #[error("{first}, and then {then}")]
    Both { first: Box<Error>, then: Box<Error> },
}

impl Error {
    pub fn problem(&self) -> Problem {
        use headshot_v4l2::Error as Device;
        match self {
            Error::Device(Device::NoCamera | Device::NotFound(_) | Device::Unplugged) => Problem::Missing,
            Error::Device(Device::Busy) => Problem::Busy,
            Error::Device(Device::Denied) => Problem::Denied,
            Error::Device(_) | Error::Restore(_) => Problem::Other,
            Error::LeftBehind { source, .. } => source.problem(),
            Error::Both { first, .. } => first.problem(),
        }
    }
}

/// Stands for Media Foundation's per-thread setup, which Linux has none of.
pub struct MfThread(());

impl MfThread {
    pub fn init() -> Result<MfThread, Error> {
        Ok(MfThread(()))
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct CameraInfo {
    /// Where the camera is plugged in and its USB ids, the same across runs.
    pub id: String,
    pub name: String,
}

/// The cameras there are, in the order headshot-v4l2 gives them, without HeadStart's own, which
/// shows what this one tracks with.
pub fn list() -> Result<Vec<CameraInfo>, Error> {
    Ok(headshot_v4l2::list()?.into_iter().filter(|c| !headstart_camera::is_own(&c.id, &c.name)).map(|c| CameraInfo { id: c.id, name: c.name }).collect())
}

/// Who runs the camera's exposure.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum Exposure {
    /// The session, with the phone's short shutter: [`crate::exposure`].
    Manual { shutter_ms: f64, gain: i32 },
    /// The camera's own auto exposure, because the session could not take it over;
    /// `frame_rate_held` says whether the camera at least agreed not to lower its frame
    /// rate to expose longer.
    Auto { reason: String, frame_rate_held: bool },
}

/// The camera's focus, held while the head is tracked: [`crate::focus`].
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum Focus {
    /// No autofocus to hold: the camera has none, or its focus was set by hand elsewhere.
    NotAuto,
    Auto,
    Locked { at: i32 },
}

/// As camera.rs samples them.
const LUMA_SAMPLES_PER_S: f64 = 2.0;
const FOCUS_READS_PER_S: f64 = 6.0;
/// V4L2_CID_BRIGHTNESS.
const CID_BRIGHTNESS: u32 = 0x0098_0900;
/// An exposure time's unit, in seconds.
const EXPOSURE_UNIT_S: f64 = 1e-4;

pub struct Camera {
    device: Device,
    /// Whether a frame has been asked for yet.
    reading: bool,
    closed: bool,
    pub name: String,
    pub format: Format,
    pub exposure: Exposure,
    pub focus: Focus,
    capture_offset_ns: Option<i64>,
    exposure_control: Option<Controller>,
    /// Watches an auto exposure the session could take over.
    dark_auto: Option<DarkAuto>,
    /// The control a setting's gain goes to: the camera's gain, or its brightness in place of one.
    light: Option<u32>,
    /// The controls' values as the session found them, put back when it closes: a camera keeps
    /// its settings for every other app. Kept in `journal` too, for the next open to put back
    /// if this session never closes.
    restore: Vec<Saved>,
    journal: Journal,
    /// Set once this session has written the record, which only it may then delete.
    recorded: bool,
    frames: u32,
    focus_hold: Option<focus::Hold>,
    /// Frames in a row with no whole picture in them.
    unreadable: u64,
    /// Where the camera's frames go for other apps to see, while one is looking.
    shared: Arc<Tap<Frame>>,
    log: Log,
}

impl Camera {
    /// Opens the camera with the id `id`. The settings the session changes are recorded in
    /// `state_dir` until it puts them back. Its frames go to `shared` too while another app looks
    /// at them, as the camera sent them: their colour is decoded off this thread.
    pub fn open(id: &str, state_dir: &Path, log: &Log, shared: Arc<Tap<Frame>>) -> Result<Camera, Error> {
        let device = Device::open(Some(id))?;
        if headstart_camera::is_own(&device.info.id, &device.info.name) {
            return Err(headshot_v4l2::Error::NotFound(id.to_string()).into());
        }
        log.line(format_args!("{}", device.about));
        let mut camera = Camera {
            name: device.info.name.clone(),
            format: device.format,
            device,
            reading: false,
            closed: false,
            exposure: Exposure::Auto { reason: String::new(), frame_rate_held: false },
            focus: Focus::NotAuto,
            capture_offset_ns: None,
            exposure_control: None,
            dark_auto: None,
            light: None,
            restore: Vec::new(),
            journal: Journal::new(state_dir, id),
            recorded: false,
            frames: 0,
            focus_hold: None,
            unreadable: 0,
            shared,
            log: log.clone(),
        };
        // A failure here closes the camera, which puts back what was changed.
        match camera.put_back_left_behind().and_then(|()| camera.take_exposure()).and_then(|()| camera.find_focus()) {
            Ok(()) => Ok(camera),
            Err(first) => Err(match camera.close() {
                Ok(()) => first,
                Err(then) => Error::Both { first: Box::new(first), then: Box::new(then) },
            }),
        }
    }

    /// Waits up to `timeout` for a frame and puts the newest one waiting in `luma` (width x
    /// height, tightly packed). Returns its capture time on [`headshot_ort::now_ns`]'s
    /// clock, or None when no picture came in that time or the newest was not whole.
    pub fn read(&mut self, luma: &mut Vec<u8>, timeout: Duration) -> Result<Option<i64>, Error> {
        // The frames that came while the tracker loaded are old.
        if !std::mem::replace(&mut self.reading, true) {
            self.device.discard()?;
        }
        let shared = &self.shared;
        let share = |raw: headshot_v4l2::Raw<'_>| {
            let Ok(()) = shared.offer(|frame| {
                raw.copy_to(frame);
                Ok::<(), std::convert::Infallible>(())
            });
        };
        let stamp = match self.device.read_with(luma, timeout, share)? {
            Read::Frame(stamp) => stamp,
            Read::Nothing => return Ok(None),
            Read::Damaged(why) => {
                if self.unreadable == 0 {
                    self.log.line(format_args!("{}: a frame could not be read: {why}", self.name));
                }
                self.unreadable += 1;
                return Ok(None);
            }
        };
        let arrival_ns = headshot_ort::now_ns() - stamp.since_arrival_ns();
        if self.unreadable > 1 {
            self.log.line(format_args!("{}: {} frames in a row could not be read", self.name, self.unreadable));
        }
        self.unreadable = 0;
        // As camera.rs: the fastest delivered frame reads as captured on arrival.
        let offset = self.capture_offset_ns.map_or(arrival_ns - stamp.device_ns, |o| o.min(arrival_ns - stamp.device_ns));
        self.capture_offset_ns = Some(offset);
        Ok(Some(stamp.device_ns + offset))
    }
}

/// The controller's exposures, log2 seconds, that lie within a range of exposure times.
fn log2_range(min: i32, max: i32) -> exposure::Range {
    let log2 = |v: i32| (f64::from(v.max(1)) * EXPOSURE_UNIT_S).log2();
    exposure::Range { min: log2(min).ceil() as i32, max: log2(max).floor() as i32, step: 1 }
}

impl Camera {
    /// The range of a control the session can set, or None when the camera has no such one.
    fn control(&self, id: u32) -> Option<exposure::Range> {
        self.device.control(id).map(|q| exposure::Range { min: q.minimum, max: q.maximum, step: q.step })
    }

    fn get(&self, id: u32, what: &'static str) -> Result<i32, Error> {
        Ok(self.device.get(id, what)?)
    }

    fn set(&self, id: u32, value: i32, what: &'static str) -> Result<(), Error> {
        Ok(self.device.set(id, value, what)?)
    }

    /// Every setting is tried whatever the one before did. Those that would not go back
    /// are handed back with the failures. One the camera refuses but already has was refused
    /// when the session set it too, and is as it was found.
    fn set_each(&self, settings: Vec<Saved>, what: &'static str) -> (Vec<Saved>, Result<(), Error>) {
        let mut kept = Vec::new();
        let mut result = Ok(());
        for s in settings {
            if let Err(e) = self.set(s.prop as u32, s.value, what) {
                if self.get(s.prop as u32, what).is_ok_and(|v| v == s.value) {
                    continue;
                }
                kept.push(s);
                result = both(result, Err(e));
            }
        }
        (kept, result)
    }

    /// A session that never closed left its settings on the camera: the ones it found go
    /// back before this one reads them as the camera's own.
    fn put_back_left_behind(&mut self) -> Result<(), Error> {
        let put_back = || -> Result<(), Error> {
            let Some(left) = self.journal.left_behind()? else { return Ok(()) };
            let (kept, result) = self.set_each(left, "putting back a setting the last session left on the camera");
            let recorded = if kept.is_empty() { self.journal.clear() } else { self.journal.write(&kept) };
            both(result, recorded.map_err(Error::from))
        };
        put_back().map_err(|e| Error::LeftBehind { path: self.journal.path().to_path_buf(), source: Box::new(e) })
    }

    /// Keeps a setting to put back, on disk before the session changes it.
    fn remember(&mut self, id: u32, value: i32) -> Result<(), Error> {
        self.restore.push(Saved { control: Control::Camera, prop: id as i32, value, flags: 0 });
        self.recorded = true;
        self.journal.write(&self.restore)?;
        Ok(())
    }

    /// Takes the exposure over where the camera lets it, else asks it at least to hold its
    /// frame rate.
    fn take_exposure(&mut self) -> Result<(), Error> {
        let takes_manual = self.control(v4l2::CID_EXPOSURE_AUTO).is_some() && self.device.offers(v4l2::CID_EXPOSURE_AUTO, v4l2::EXPOSURE_MANUAL as u32);
        let reason = match (self.control(v4l2::CID_EXPOSURE_ABSOLUTE), self.control(v4l2::CID_GAIN)) {
            (None, _) => "the camera offers no exposure control".to_string(),
            _ if !takes_manual => "the camera does not take a manual exposure".to_string(),
            (Some(time), None) => {
                self.watch_auto(log2_range(time.min, time.max));
                "the camera takes no manual gain, so a short shutter would leave the picture dark".to_string()
            }
            (Some(time), Some(gain_range)) => {
                let gain = self.get(v4l2::CID_GAIN, "reading the camera's gain")?;
                match Controller::new(log2_range(time.min, time.max), (gain_range, gain), 1.0 / self.format.fps) {
                    Ok(ctl) => {
                        self.remember_exposure()?;
                        self.remember(v4l2::CID_GAIN, gain)?;
                        self.light = Some(v4l2::CID_GAIN);
                        self.set(v4l2::CID_EXPOSURE_AUTO, v4l2::EXPOSURE_MANUAL, "taking over the camera's exposure")?;
                        let setting = ctl.setting();
                        self.exposure_control = Some(ctl);
                        return self.apply(setting);
                    }
                    Err(why) => why,
                }
            }
        };
        let held = self.hold_frame_rate()?;
        self.exposure = match held {
            Ok(()) => Exposure::Auto { reason, frame_rate_held: true },
            Err(why) => Exposure::Auto { reason: format!("{reason}, and did not take the setting that holds its frame rate ({why})"), frame_rate_held: false },
        };
        Ok(())
    }

    fn remember_exposure(&mut self) -> Result<(), Error> {
        let auto = self.get(v4l2::CID_EXPOSURE_AUTO, "reading the camera's exposure")?;
        // The mode first: a camera on auto refuses an exposure time, and puts its own in place
        // of one.
        self.remember(v4l2::CID_EXPOSURE_AUTO, auto)?;
        if auto == v4l2::EXPOSURE_MANUAL {
            let time = self.get(v4l2::CID_EXPOSURE_ABSOLUTE, "reading the camera's exposure")?;
            self.remember(v4l2::CID_EXPOSURE_ABSOLUTE, time)?;
        }
        Ok(())
    }

    fn watch_auto(&mut self, exposure: exposure::Range) {
        let brightness = self.control(CID_BRIGHTNESS).and_then(|range| {
            // Set to what it is: a camera may list a control and refuse it.
            let value = self.get(CID_BRIGHTNESS, "reading the camera's brightness");
            match value.and_then(|v| self.set(CID_BRIGHTNESS, v, "setting the camera's brightness").map(|()| v)) {
                Ok(value) => Some((range, value)),
                Err(e) => {
                    self.log.line(format_args!("{}: its brightness control is not used: {e}", self.name));
                    None
                }
            }
        });
        match DarkAuto::new(exposure, brightness, 1.0 / self.format.fps) {
            Ok(watch) => {
                self.light = brightness.map(|_| CID_BRIGHTNESS);
                self.dark_auto = Some(watch);
            }
            Err(why) => self.log.line(format_args!("{}: its auto exposure stays on even where it leaves the picture dark: {why}", self.name)),
        }
    }

    /// Takes the exposure over to try `setting`, with what it was kept to put back.
    fn try_setting(&mut self, setting: Setting) -> Result<(), Error> {
        if !self.restore.iter().any(|s| s.prop as u32 == v4l2::CID_EXPOSURE_AUTO) {
            self.remember_exposure()?;
            if let Some(id) = self.light {
                let value = self.get(id, "reading the camera's brightness")?;
                self.remember(id, value)?;
            }
        }
        self.set(v4l2::CID_EXPOSURE_AUTO, v4l2::EXPOSURE_MANUAL, "taking over the camera's exposure")?;
        self.send(setting)
    }

    fn give_exposure_back(&mut self) -> Result<(), Error> {
        let ours = [Some(v4l2::CID_EXPOSURE_AUTO), Some(v4l2::CID_EXPOSURE_ABSOLUTE), self.light];
        let found = self.restore.iter().copied().filter(|s| ours.contains(&Some(s.prop as u32))).collect();
        self.set_each(found, "giving the camera's exposure back").1
    }

    fn mind_auto(&mut self, look: exposure::Look) -> Result<(), Error> {
        let Some(step) = self.dark_auto.as_mut().and_then(|d| d.on_look(look)) else { return Ok(()) };
        match step {
            Step::Try(setting) => {
                // A camera that refuses what it said it takes is still one to track with.
                if let Err(e) = self.try_setting(setting) {
                    self.log.line(format_args!("{}: its auto exposure leaves the picture dark, and it did not let the session try its own: {e}", self.name));
                    self.dark_auto = None;
                    self.give_exposure_back()?;
                }
            }
            Step::Keep(controller) => {
                let setting = controller.setting();
                self.dark_auto = None;
                self.exposure_control = Some(controller);
                self.apply(setting)?;
                self.log.line(format_args!("{}: its auto exposure left the picture dark, so the session runs its exposure: {:?}", self.name, self.exposure));
            }
            Step::GiveBack => {
                self.give_exposure_back()?;
                self.log.line(format_args!("{}: the picture is dark, and the session's own exposure made it no better than the camera's", self.name));
            }
        }
        Ok(())
    }

    /// Tells the camera it may not drop its frame rate to expose longer. Many cameras do not
    /// offer the control; that is the inner error, reported and not a failure.
    fn hold_frame_rate(&mut self) -> Result<Result<(), String>, Error> {
        let id = v4l2::CID_EXPOSURE_AUTO_PRIORITY;
        if self.control(id).is_none() {
            return Ok(Err("it has none".into()));
        }
        let value = self.get(id, "reading the camera's exposure priority")?;
        self.remember(id, value)?;
        Ok(self.set(id, 0, "holding the camera's frame rate").map_err(|e| e.to_string()))
    }

    fn apply(&mut self, setting: Setting) -> Result<(), Error> {
        self.send(setting)?;
        self.exposure = Exposure::Manual { shutter_ms: 1000.0 * 2f64.powi(setting.exposure_log2), gain: setting.gain };
        Ok(())
    }

    fn send(&self, setting: Setting) -> Result<(), Error> {
        let shutter_s = 2f64.powi(setting.exposure_log2);
        self.set(v4l2::CID_EXPOSURE_ABSOLUTE, (shutter_s / EXPOSURE_UNIT_S).round() as i32, "setting the camera's exposure")?;
        match self.light {
            Some(id) => self.set(id, setting.gain, "setting the camera's gain"),
            None => Ok(()),
        }
    }

    fn find_focus(&mut self) -> Result<(), Error> {
        let (Some(range), Some(_)) = (self.control(v4l2::CID_FOCUS_ABSOLUTE), self.control(v4l2::CID_FOCUS_AUTO)) else { return Ok(()) };
        if self.get(v4l2::CID_FOCUS_AUTO, "reading the camera's focus")? != 0 {
            self.remember(v4l2::CID_FOCUS_AUTO, 1)?;
            self.focus = Focus::Auto;
            self.focus_hold = Some(focus::Hold::new(range.step));
        }
        Ok(())
    }

    /// Called after every picture the camera sends, as camera.rs's is.
    pub fn after_frame(&mut self, luma: &[u8], tracking: bool) -> Result<(), Error> {
        self.frames = self.frames.wrapping_add(1);
        let fps = self.format.fps;
        let every = move |per_s: f64| ((fps / per_s).round() as u32).max(1);
        if self.frames % every(LUMA_SAMPLES_PER_S) == 0 {
            let look = exposure::centre_look(luma, self.format.width as usize, self.format.height as usize);
            if let Some(setting) = self.exposure_control.as_mut().and_then(|c| c.on_luma(look.mean)) {
                self.apply(setting)?;
            }
            self.mind_auto(look)?;
        }
        let lens = match self.focus {
            Focus::Auto if self.frames % every(FOCUS_READS_PER_S) == 0 => Some(self.get(v4l2::CID_FOCUS_ABSOLUTE, "reading the camera's focus")?),
            _ => None,
        };
        let Some(hold) = &mut self.focus_hold else { return Ok(()) };
        match hold.tick(tracking, lens, Instant::now()) {
            Some(Act::Lock(at)) => {
                self.set(v4l2::CID_FOCUS_AUTO, 0, "holding the camera's focus")?;
                self.set(v4l2::CID_FOCUS_ABSOLUTE, at, "holding the camera's focus")?;
                self.focus = Focus::Locked { at };
            }
            Some(Act::Release) => {
                self.set(v4l2::CID_FOCUS_AUTO, 1, "handing the focus back to autofocus")?;
                self.focus = Focus::Auto;
            }
            None => {}
        }
        Ok(())
    }

    /// Puts the camera's settings back and lets the camera go, as the drop does, but hands a
    /// failure back instead of panicking.
    pub fn close(mut self) -> Result<(), Error> {
        self.shut()
    }

    /// While it still streams: a camera may sleep, and take no setting, once it stops, which it
    /// does as `device` drops.
    fn shut(&mut self) -> Result<(), Error> {
        if std::mem::replace(&mut self.closed, true) {
            return Ok(());
        }
        self.put_back()
    }

    /// A setting that will not go back stays in the record on disk, for the next open.
    fn put_back(&mut self) -> Result<(), Error> {
        let found = std::mem::take(&mut self.restore);
        let (kept, result) = self.set_each(found, "putting the camera's setting back");
        let recorded = if !kept.is_empty() {
            self.journal.write(&kept)
        } else if self.recorded {
            self.journal.clear()
        } else {
            Ok(())
        };
        both(result, recorded.map_err(Error::from))
    }
}

fn both(first: Result<(), Error>, then: Result<(), Error>) -> Result<(), Error> {
    match (first, then) {
        (Ok(()), Ok(())) => Ok(()),
        (Err(e), Ok(())) | (Ok(()), Err(e)) => Err(e),
        (Err(first), Err(then)) => Err(Error::Both { first: Box::new(first), then: Box::new(then) }),
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        self.shut().expect("closing the camera");
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_camera_s_id_names_its_listed_field_of_view() {
        let id = "v4l2#vid_045e&pid_0772&mi_00#usb-0000:02:00.0-11#0";
        assert_eq!(headshot::camera_fov::listed_fov(id).map(|l| l.fov_deg), Some(75.0));
    }

    #[test]
    fn exposure_times_become_the_doublings_within_them() {
        // 100 us to 1 s: 2^-13 s is 122 us.
        assert_eq!(log2_range(1, 10000), exposure::Range { min: -13, max: 0, step: 1 });
    }
}
