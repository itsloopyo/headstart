// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Webcam capture through Media Foundation: the device's own format is chosen, Media
//! Foundation decodes it to NV12, and the tracker is handed the luma plane.

mod callback;

use std::path::Path;
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, TryRecvError};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use headstart_camera::{share::Frame, tap::Tap};
use headshot::camera::{choose_format, Camera as CameraKind};
pub use headshot::camera::Format;
use serde::Serialize;
use windows::core::{Interface, BOOL, GUID, HRESULT, PWSTR};
use windows::Win32::Foundation::{E_ACCESSDENIED, E_NOINTERFACE, E_NOTIMPL};
use windows::Win32::Media::DirectShow::{
    CameraControl_Exposure, CameraControl_Flags_Auto, CameraControl_Flags_Manual, CameraControl_Focus, IAMCameraControl, IAMVideoProcAmp,
    VideoProcAmp_Flags_Manual, VideoProcAmp_Gain,
};
use windows::Win32::Media::KernelStreaming::{
    IKsControl, KSIDENTIFIER, KSIDENTIFIER_0, KSIDENTIFIER_0_0, KSPROPERTY_CAMERACONTROL_AUTO_EXPOSURE_PRIORITY,
    KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL, KSPROPERTY_CAMERACONTROL_S, KSPROPERTY_TYPE_GET, KSPROPERTY_TYPE_SET, PROPSETID_VIDCAP_CAMERACONTROL,
};
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::{CoInitializeEx, CoTaskMemFree, CoUninitialize, COINIT_MULTITHREADED};

use crate::exposure::{self, Controller, Setting};
use crate::focus::{self, Act};
use crate::log::Log;
use crate::restore::{self, Control, Journal, Saved};
use crate::session::Problem;

use callback::{reader_callback, request, Event, Geometry, STREAM};

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("{what}: {source}")]
    Windows { what: &'static str, source: windows::core::Error },
    #[error("no camera with the id {0}")]
    NotFound(String),
    #[error("{0} offers no video format")]
    NoFormat(String),
    #[error("the camera stopped sending frames")]
    EndOfStream,
    #[error("reading a frame: {0}")]
    Read(windows::core::Error),
    /// MF_E_HW_MFT_FAILED_START_STREAMING, which a LifeCam Studio already streaming to
    /// another process gave a second one (2026-11-08).
    #[error("the camera would not start streaming; another app may be using it ({0})")]
    Busy(windows::core::Error),
    #[error("{0}: not UTF-16")]
    Text(&'static str),
    #[error("the camera's settings record: {0}")]
    Restore(#[from] restore::Error),
    #[error("a setting to put back through the camera's {0}, which this camera does not have")]
    NoControl(Control),
    #[error("putting back what an earlier session left on the camera, recorded in {path} (delete it to open the camera as it is now): {source}")]
    LeftBehind { path: std::path::PathBuf, source: Box<Error> },
    #[error("the camera's reader did not finish its flush within {0:?}")]
    Flush(Duration),
    #[error("{first}, and then {then}")]
    Both { first: Box<Error>, then: Box<Error> },
}

impl Error {
    pub fn problem(&self) -> Problem {
        match self {
            Error::NotFound(_) => Problem::Missing,
            Error::Busy(_) => Problem::Busy,
            Error::Windows { source, .. } | Error::Read(source) => match source.code() {
                MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED => Problem::Missing,
                MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED | MF_E_HW_MFT_FAILED_START_STREAMING => Problem::Busy,
                E_ACCESSDENIED => Problem::Denied,
                _ => Problem::Other,
            },
            Error::LeftBehind { source, .. } => source.problem(),
            Error::Both { first, .. } => first.problem(),
            _ => Problem::Other,
        }
    }
}

trait Context<T> {
    fn context(self, what: &'static str) -> Result<T, Error>;
}

impl<T> Context<T> for windows::core::Result<T> {
    fn context(self, what: &'static str) -> Result<T, Error> {
        self.map_err(|source| Error::Windows { what, source })
    }
}

/// COM and Media Foundation for the life of the value, on the thread that made it.
pub struct MfThread(());

impl MfThread {
    pub fn init() -> Result<MfThread, Error> {
        unsafe {
            CoInitializeEx(None, COINIT_MULTITHREADED).ok().context("initialising COM")?;
            if let Err(e) = MFStartup(MF_VERSION, MFSTARTUP_FULL) {
                CoUninitialize();
                return Err(Error::Windows { what: "starting Media Foundation", source: e });
            }
        }
        Ok(MfThread(()))
    }
}

impl Drop for MfThread {
    fn drop(&mut self) {
        unsafe {
            MFShutdown().expect("shutting Media Foundation down");
            CoUninitialize();
        }
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct CameraInfo {
    /// The device's symbolic link, stable across runs.
    pub id: String,
    pub name: String,
}

fn string_attr(a: &IMFActivate, key: &GUID, what: &'static str) -> Result<String, Error> {
    unsafe {
        let mut p = PWSTR::null();
        let mut len = 0u32;
        a.GetAllocatedString(key, &mut p, &mut len).context(what)?;
        let s = p.to_string();
        CoTaskMemFree(Some(p.0 as *const _));
        s.map_err(|_| Error::Text(what))
    }
}

fn info(a: &IMFActivate) -> Result<CameraInfo, Error> {
    Ok(CameraInfo {
        id: string_attr(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, "reading a camera's id")?,
        name: string_attr(a, &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, "reading a camera's name")?,
    })
}

/// Every camera but HeadStart's own, which shows what this one tracks with.
fn devices() -> Result<Vec<IMFActivate>, Error> {
    unsafe {
        let mut attrs = None;
        MFCreateAttributes(&mut attrs, 1).context("creating device attributes")?;
        let attrs = attrs.expect("MFCreateAttributes succeeded");
        attrs.SetGUID(&MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID).context("asking for video devices")?;
        let mut list: *mut Option<IMFActivate> = std::ptr::null_mut();
        let mut count = 0u32;
        MFEnumDeviceSources(&attrs, &mut list, &mut count).context("listing cameras")?;
        let mut out = Vec::with_capacity(count as usize);
        for i in 0..count as usize {
            if let Some(a) = (*list.add(i)).take() {
                out.push(a);
            }
        }
        if !list.is_null() {
            CoTaskMemFree(Some(list as *const _));
        }
        let mut others = Vec::with_capacity(out.len());
        for a in out {
            // (A camera whose name cannot be read is another's: HeadStart's has one.)
            if !info(&a).is_ok_and(|i| headstart_camera::is_own(&i.id, &i.name)) {
                others.push(a);
            }
        }
        Ok(others)
    }
}

/// The device with the symbolic link `id`.
fn device(id: &str) -> Result<IMFActivate, Error> {
    for a in devices()? {
        if string_attr(&a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, "reading a camera's id")? == id {
            return Ok(a);
        }
    }
    Err(Error::NotFound(id.to_string()))
}

/// The video capture devices, in the order Windows lists them, without HeadStart's own. Call inside an [`MfThread`].
pub fn list() -> Result<Vec<CameraInfo>, Error> {
    devices()?.iter().map(info).collect()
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

/// Brightness samples a second: the phone's.
const LUMA_SAMPLES_PER_S: f64 = 2.0;
/// Reads a second of where autofocus has the lens: often enough to see it rest for
/// [`focus::SETTLED_AFTER`], few enough to keep the USB control reads off most frames.
const FOCUS_READS_PER_S: f64 = 6.0;

pub struct Camera {
    activate: IMFActivate,
    source: IMFMediaSource,
    /// The reader, shared with its callback, which asks for each next frame. Emptied by the
    /// drop before it flushes.
    reader: Arc<Mutex<Option<IMFSourceReader>>>,
    events: Receiver<Event>,
    /// Frame buffers a read is done with, which the callback fills again.
    spare: Arc<Mutex<Vec<Vec<u8>>>>,
    /// Set once the first request is out, at the first read, so no frames pile up while
    /// the tracker loads; the callback asks for each one after it.
    asking: bool,
    pub name: String,
    pub format: Format,
    pub exposure: Exposure,
    pub focus: Focus,
    capture_offset_ns: Option<i64>,
    camera_control: Option<IAMCameraControl>,
    proc_amp: Option<IAMVideoProcAmp>,
    exposure_control: Option<Controller>,
    /// The controls' values and flags as the session found them, put back when it closes:
    /// UVC settings stay on the camera for every other app. Kept in `journal` too, for the
    /// next open to put back if this session never closes.
    restore: Vec<Saved>,
    journal: Journal,
    /// Set once this session has written the record, which only it may then delete: a
    /// record it could not put back stays for the next open.
    recorded: bool,
    frames: u32,
    /// Set when the camera has an autofocus to hold.
    focus_hold: Option<focus::Hold>,
}

/// Frame buffers kept for the callback to fill again. A read after a stall is done with as
/// many as queued up meanwhile, and the rest of those are freed.
const SPARE_FRAMES: usize = 4;

/// How long [`Camera`]'s drop waits for the reader to give back its last request.
const FLUSH_WAIT: Duration = Duration::from_secs(2);
const FAILED_EVENT_WAIT: Duration = Duration::from_millis(200);

/// A video subtype's FourCC (YUY2, MJPG, NV12), or the whole GUID for one that has none.
fn fourcc(subtype: GUID) -> String {
    let bytes = subtype.data1.to_le_bytes();
    if subtype.data2 == 0x0000 && subtype.data3 == 0x0010 && bytes.iter().all(|b| b.is_ascii_graphic() || *b == b' ') {
        String::from_utf8_lossy(&bytes).trim_end().to_string()
    } else {
        format!("{subtype:?}")
    }
}

fn unpack(v: u64) -> (u32, u32) {
    ((v >> 32) as u32, v as u32)
}

impl Camera {
    /// Opens the camera with the symbolic link `id`. Call inside an [`MfThread`]. The
    /// settings the session changes are recorded in `state_dir` until it puts them back. Its
    /// pictures go to `shared` too, in colour, while another app looks at them.
    pub fn open(id: &str, state_dir: &Path, log: &Log, shared: Arc<Tap<Frame>>) -> Result<Camera, Error> {
        let activate = device(id)?;
        let name = string_attr(&activate, &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, "reading the camera's name")?;
        let (tx, events) = mpsc::channel();
        let geometry = Arc::new(OnceLock::new());
        // The windows crate marks no COM interface Send; Media Foundation's are free-threaded,
        // and the callback that shares this runs on Media Foundation's own threads.
        #[allow(clippy::arc_with_non_send_sync)]
        let slot = Arc::new(Mutex::new(None));
        let spare = Arc::new(Mutex::new(Vec::new()));
        let callback = reader_callback(tx, geometry.clone(), slot.clone(), name.clone(), log.clone(), spare.clone(), shared);
        unsafe {
            let source: IMFMediaSource = activate.ActivateObject().context("opening the camera")?;
            let opened = Self::configure(&source, &name, callback, &geometry, log).and_then(|(reader, format)| {
                let camera_control: Option<IAMCameraControl> = supported(source.cast(), "reading the camera's controls")?;
                let proc_amp: Option<IAMVideoProcAmp> = supported(source.cast(), "reading the camera's picture controls")?;
                Ok((reader, format, camera_control, proc_amp))
            });
            match opened {
                Ok((reader, format, camera_control, proc_amp)) => {
                    *slot.lock().expect("the camera's reader slot") = Some(reader);
                    let mut camera = Camera {
                        camera_control,
                        proc_amp,
                        activate,
                        source,
                        reader: slot,
                        events,
                        spare,
                        asking: false,
                        name,
                        format,
                        exposure: Exposure::Auto { reason: String::new(), frame_rate_held: false },
                        focus: Focus::NotAuto,
                        capture_offset_ns: None,
                        exposure_control: None,
                        restore: Vec::new(),
                        journal: Journal::new(state_dir, id),
                        recorded: false,
                        frames: 0,
                        focus_hold: None,
                    };
                    // A failure here closes the camera, which puts back what was changed. Closed
                    // rather than dropped: a put-back that fails too is an error, not a panic.
                    let set_up = camera.put_back_left_behind().and_then(|()| camera.take_exposure()).and_then(|()| camera.find_focus());
                    match set_up {
                        Ok(()) => Ok(camera),
                        Err(first) => Err(and_then_failed(first, camera.close())),
                    }
                }
                Err(e) => {
                    let shut = source.Shutdown().context("closing the camera after a failed open");
                    let released = activate.ShutdownObject().context("releasing the camera after a failed open");
                    Err(and_then_failed(e, both(shut, released)))
                }
            }
        }
    }

    unsafe fn configure(source: &IMFMediaSource, name: &str, callback: IMFSourceReaderCallback, geometry: &OnceLock<Geometry>, log: &Log) -> Result<(IMFSourceReader, Format), Error> {
        unsafe {
            let pd = source.CreatePresentationDescriptor().context("reading the camera's streams")?;
            let mut selected = BOOL(0);
            let mut sd = None;
            pd.GetStreamDescriptorByIndex(0, &mut selected, &mut sd).context("reading the camera's video stream")?;
            let handler = sd.expect("GetStreamDescriptorByIndex succeeded").GetMediaTypeHandler().context("reading the camera's formats")?;
            let count = handler.GetMediaTypeCount().context("counting the camera's formats")?;
            let mut types = Vec::new();
            let mut formats = Vec::new();
            let mut offered: Vec<(u32, u32, String, Vec<f64>)> = Vec::new();
            for i in 0..count {
                let t = handler.GetMediaTypeByIndex(i).context("reading a camera format")?;
                let (w, h) = unpack(t.GetUINT64(&MF_MT_FRAME_SIZE).context("reading a format's size")?);
                let (num, den) = unpack(t.GetUINT64(&MF_MT_FRAME_RATE).context("reading a format's frame rate")?);
                if den == 0 {
                    continue;
                }
                let fps = num as f64 / den as f64;
                let subtype = fourcc(t.GetGUID(&MF_MT_SUBTYPE).context("reading a format's encoding")?);
                match offered.iter_mut().find(|(ow, oh, os, _)| (*ow, *oh) == (w, h) && *os == subtype) {
                    Some((_, _, _, rates)) => rates.push(fps),
                    None => offered.push((w, h, subtype, vec![fps])),
                }
                formats.push(Format { width: w, height: h, fps });
                types.push(t);
            }
            let listed: Vec<String> = offered
                .iter()
                .map(|(w, h, subtype, rates)| format!("{w}x{h} {subtype} at {}", rates.iter().map(|r| format!("{r:.2}").trim_end_matches('0').trim_end_matches('.').to_string()).collect::<Vec<_>>().join("/")))
                .collect();
            log.line(format_args!("{name} offers {}", listed.join(", ")));
            let chosen = choose_format(&formats, CameraKind::Webcam).ok_or_else(|| Error::NoFormat(name.to_string()))?;
            handler.SetCurrentMediaType(&types[chosen]).context("choosing the camera format")?;
            let format = formats[chosen];

            let mut attrs = None;
            MFCreateAttributes(&mut attrs, 3).context("creating reader attributes")?;
            let attrs = attrs.expect("MFCreateAttributes succeeded");
            attrs.SetUnknown(&MF_SOURCE_READER_ASYNC_CALLBACK, &callback).context("asking for frames as they arrive")?;
            attrs.SetUINT32(&MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, 1).context("asking for format conversion")?;
            attrs.SetUINT32(&MF_LOW_LATENCY, 1).context("asking for low latency")?;
            let reader = MFCreateSourceReaderFromMediaSource(source, &attrs).context("creating the frame reader")?;
            let out = MFCreateMediaType().context("creating the output format")?;
            out.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video).context("setting the output format")?;
            out.SetGUID(&MF_MT_SUBTYPE, &MFVideoFormat_NV12).context("setting the output format")?;
            out.SetUINT64(&MF_MT_FRAME_SIZE, ((format.width as u64) << 32) | format.height as u64).context("setting the output size")?;
            reader.SetCurrentMediaType(STREAM, None, &out).context("asking for NV12 frames")?;
            let current = reader.GetCurrentMediaType(STREAM).context("reading the output format")?;
            let (w, h) = unpack(current.GetUINT64(&MF_MT_FRAME_SIZE).context("reading the output size")?);
            let format = Format { width: w, height: h, ..format };
            // Media Foundation's rule for a type that does not carry its stride.
            let stride = match current.GetUINT32(&MF_MT_DEFAULT_STRIDE) {
                Ok(s) => s as i32,
                Err(_) => MFGetStrideForBitmapInfoHeader(MFVideoFormat_NV12.data1, w).context("working out the frame stride")?,
            }
            .unsigned_abs() as usize;
            geometry.set(Geometry { width: w as usize, height: h as usize, stride }).ok().expect("the geometry is set once");
            Ok((reader, format))
        }
    }

    /// Waits up to `timeout` for a frame and puts the newest one waiting in `luma` (width x
    /// height, tightly packed). Returns its capture time on [`headshot_ort::now_ns`]'s
    /// clock, or None when no picture came in that time or the reader answered without one.
    ///
    /// The callback keeps a request out, so frames arrive in the channel as the camera sends
    /// them and every read takes all that came since the last, keeping the newest. Media
    /// Foundation queues the frames nobody has asked for and hands them over oldest first:
    /// a LifeCam Studio asked for one frame every 70 ms gave frames 150 to 190 ms old
    /// (2026-11-08).
    pub fn read(&mut self, luma: &mut Vec<u8>, timeout: Duration) -> Result<Option<i64>, Error> {
        if !self.asking {
            self.ask()?;
            self.asking = true;
        }
        let mut event = match self.events.recv_timeout(timeout) {
            Ok(e) => e,
            Err(RecvTimeoutError::Timeout) => return Ok(None),
            Err(RecvTimeoutError::Disconnected) => unreachable!("the reader holds the callback while the camera is open"),
        };
        let mut capture_ns = None;
        loop {
            match event {
                Event::Frame { luma: frame, device_ns, arrival_ns } => {
                    let done = std::mem::replace(luma, frame);
                    {
                        let mut spare = self.spare.lock().expect("the camera's spare frame buffers");
                        if spare.len() < SPARE_FRAMES {
                            spare.push(done);
                        }
                    }
                    // Sample times are on the device's clock. The offset to ours is the
                    // smallest seen arrival delay, so the fastest delivered frame reads as
                    // captured on arrival and the clocks never cross.
                    let offset = self.capture_offset_ns.map_or(arrival_ns - device_ns, |o| o.min(arrival_ns - device_ns));
                    self.capture_offset_ns = Some(offset);
                    capture_ns = Some(device_ns + offset);
                }
                Event::Empty => {}
                // The callback asks for nothing after either, so no request is left out.
                Event::EndOfStream => {
                    self.asking = false;
                    return Err(Error::EndOfStream);
                }
                Event::Failed(e) => {
                    self.asking = false;
                    return Err(if e.code() == MF_E_HW_MFT_FAILED_START_STREAMING { Error::Busy(e) } else { Error::Read(e) });
                }
                Event::Flushed => unreachable!("only the drop flushes"),
            }
            event = match self.events.try_recv() {
                Ok(e) => e,
                Err(TryRecvError::Empty) => return Ok(capture_ns),
                Err(TryRecvError::Disconnected) => unreachable!("the reader holds the callback while the camera is open"),
            };
        }
    }

    /// Puts out the first request.
    fn ask(&self) -> Result<(), Error> {
        let reader = self.reader.lock().expect("the camera's reader slot");
        request(reader.as_ref().expect("the reader is set until the drop")).context("asking for a frame")
    }
}

impl Camera {
    fn set(&self, s: Saved, what: &'static str) -> Result<(), Error> {
        match s.control {
            Control::Camera => self.camera_set(s.prop, s.value, s.flags, what),
            Control::Amp => {
                let amp = self.proc_amp.as_ref().ok_or(Error::NoControl(s.control))?;
                unsafe { amp.Set(s.prop, s.value, s.flags) }.context(what)
            }
            Control::Ks => exposure_priority(&self.source, KSPROPERTY_TYPE_SET, s.value, s.flags as u32).map(|_| ()).context(what),
        }
    }

    /// Every setting is tried whatever the one before did. Those that would not go back
    /// are handed back with the failures.
    fn set_each(&self, settings: Vec<Saved>, what: &'static str) -> (Vec<Saved>, Result<(), Error>) {
        let mut kept = Vec::new();
        let mut result = Ok(());
        for s in settings {
            if let Err(e) = self.set(s, what) {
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
            let Some(left) = self.journal.left_behind()? else {
                return Ok(());
            };
            let (kept, result) = self.set_each(left, "putting back a setting the last session left on the camera");
            let recorded = if kept.is_empty() { self.journal.clear() } else { self.journal.write(&kept) };
            both(result, recorded.map_err(Error::from))
        };
        put_back().map_err(|e| Error::LeftBehind { path: self.journal.path().to_path_buf(), source: Box::new(e) })
    }

    /// Keeps a setting to put back, on disk before the session changes it.
    fn remember(&mut self, s: Saved) -> Result<(), Error> {
        self.restore.push(s);
        self.recorded = true;
        self.journal.write(&self.restore)?;
        Ok(())
    }

    fn camera_range(&self, prop: i32, what: &'static str) -> Result<Option<(exposure::Range, i32)>, Error> {
        let Some(cc) = &self.camera_control else {
            return Ok(None);
        };
        let (mut min, mut max, mut step, mut default, mut caps) = (0, 0, 0, 0, 0);
        let ranged = unsafe { cc.GetRange(prop, &mut min, &mut max, &mut step, &mut default, &mut caps) };
        Ok(supported(ranged, what)?.map(|()| (exposure::Range { min, max, step }, caps)))
    }

    fn camera_control(&self) -> Result<&IAMCameraControl, Error> {
        self.camera_control.as_ref().ok_or(Error::NoControl(Control::Camera))
    }

    fn camera_get(&self, prop: i32, what: &'static str) -> Result<(i32, i32), Error> {
        let (mut value, mut flags) = (0, 0);
        unsafe { self.camera_control()?.Get(prop, &mut value, &mut flags) }.context(what)?;
        Ok((value, flags))
    }

    fn camera_set(&self, prop: i32, value: i32, flags: i32, what: &'static str) -> Result<(), Error> {
        unsafe { self.camera_control()?.Set(prop, value, flags) }.context(what)
    }

    /// The camera's gain range and value, where it takes a manual gain.
    fn gain(&self) -> Result<Option<(exposure::Range, i32, i32)>, Error> {
        let Some(amp) = &self.proc_amp else {
            return Ok(None);
        };
        let (mut min, mut max, mut step, mut default, mut caps) = (0, 0, 0, 0, 0);
        let ranged = unsafe { amp.GetRange(VideoProcAmp_Gain.0, &mut min, &mut max, &mut step, &mut default, &mut caps) };
        if supported(ranged, "reading the camera's gain range")?.is_none() || caps & VideoProcAmp_Flags_Manual.0 == 0 {
            return Ok(None);
        }
        let (mut value, mut flags) = (0, 0);
        unsafe { amp.Get(VideoProcAmp_Gain.0, &mut value, &mut flags) }.context("reading the camera's gain")?;
        Ok(Some((exposure::Range { min, max, step }, value, flags)))
    }

    /// Takes the exposure over where the camera lets it, else asks it at least to hold its
    /// frame rate.
    fn take_exposure(&mut self) -> Result<(), Error> {
        let reason = match self.camera_range(CameraControl_Exposure.0, "reading the camera's exposure range")? {
            None => "the camera offers no exposure control".to_string(),
            Some((_, caps)) if caps & CameraControl_Flags_Manual.0 == 0 => "the camera does not take a manual exposure".to_string(),
            Some((range, _)) => match self.gain()? {
                None => "the camera takes no manual gain, so a short shutter would leave the picture dark".to_string(),
                Some((gain_range, gain, gain_flags)) => match Controller::new(range, (gain_range, gain), 1.0 / self.format.fps) {
                    Ok(ctl) => {
                        let (value, flags) = self.camera_get(CameraControl_Exposure.0, "reading the camera's exposure")?;
                        self.remember(Saved { control: Control::Camera, prop: CameraControl_Exposure.0, value, flags })?;
                        self.remember(Saved { control: Control::Amp, prop: VideoProcAmp_Gain.0, value: gain, flags: gain_flags })?;
                        let setting = ctl.setting();
                        self.exposure_control = Some(ctl);
                        return self.apply(setting);
                    }
                    Err(why) => why,
                },
            },
        };
        self.exposure = match self.hold_frame_rate()? {
            Ok(()) => Exposure::Auto { reason, frame_rate_held: true },
            Err(e) => Exposure::Auto { reason: format!("{reason}, and did not take the setting that holds its frame rate ({e})"), frame_rate_held: false },
        };
        Ok(())
    }

    /// Turns auto exposure priority off, so the camera may not drop its frame rate to expose
    /// longer, keeping what it was to put back. Many cameras do not offer the control; that
    /// is the inner error, reported and not a failure.
    fn hold_frame_rate(&mut self) -> Result<Result<(), String>, Error> {
        let value = match exposure_priority(&self.source, KSPROPERTY_TYPE_GET, 0, 0) {
            Ok(value) => value,
            Err(e) => return Ok(Err(e.message())),
        };
        // Put back with the flag this write goes in with: what a driver reports on a read
        // is not known to be what it takes on a write.
        let manual = KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL as u32;
        self.remember(Saved { control: Control::Ks, prop: KSPROPERTY_CAMERACONTROL_AUTO_EXPOSURE_PRIORITY.0, value, flags: manual as i32 })?;
        match exposure_priority(&self.source, KSPROPERTY_TYPE_SET, 0, manual) {
            Ok(_) => Ok(Ok(())),
            Err(e) => {
                // Nothing was changed, so there is nothing to put back at the close.
                self.restore.pop();
                self.journal.write(&self.restore)?;
                Ok(Err(e.message()))
            }
        }
    }

    fn apply(&mut self, setting: Setting) -> Result<(), Error> {
        self.camera_set(CameraControl_Exposure.0, setting.exposure_log2, CameraControl_Flags_Manual.0, "setting the camera's exposure")?;
        let amp = self.proc_amp.as_ref().expect("a gain setting comes from the camera's gain range");
        unsafe { amp.Set(VideoProcAmp_Gain.0, setting.gain, VideoProcAmp_Flags_Manual.0) }.context("setting the camera's gain")?;
        self.exposure = Exposure::Manual { shutter_ms: 1000.0 * 2f64.powi(setting.exposure_log2), gain: setting.gain };
        Ok(())
    }

    fn find_focus(&mut self) -> Result<(), Error> {
        let (auto, manual) = (CameraControl_Flags_Auto.0, CameraControl_Flags_Manual.0);
        let step = match self.camera_range(CameraControl_Focus.0, "reading the camera's focus range")? {
            Some((range, caps)) if caps & auto != 0 && caps & manual != 0 => range.step,
            _ => return Ok(()),
        };
        let (value, flags) = self.camera_get(CameraControl_Focus.0, "reading the camera's focus")?;
        if flags & auto != 0 {
            self.remember(Saved { control: Control::Camera, prop: CameraControl_Focus.0, value, flags })?;
            self.focus = Focus::Auto;
            self.focus_hold = Some(focus::Hold::new(step));
        }
        Ok(())
    }

    /// Called after every picture the camera sends, tracked or not, with whether the head is
    /// tracked: samples the brightness for the exposure, and holds the focus while the head is
    /// tracked. The sample intervals are counted in camera frames, so they rely on that.
    pub fn after_frame(&mut self, luma: &[u8], tracking: bool) -> Result<(), Error> {
        self.frames = self.frames.wrapping_add(1);
        let fps = self.format.fps;
        let every = move |per_s: f64| ((fps / per_s).round() as u32).max(1);
        if self.frames % every(LUMA_SAMPLES_PER_S) == 0 {
            let (w, h) = (self.format.width as usize, self.format.height as usize);
            let sample = exposure::centre_luma(luma, w, h);
            if let Some(setting) = self.exposure_control.as_mut().and_then(|c| c.on_luma(sample)) {
                self.apply(setting)?;
            }
        }
        let lens = match self.focus {
            Focus::Auto if self.frames % every(FOCUS_READS_PER_S) == 0 => Some(self.camera_get(CameraControl_Focus.0, "reading the camera's focus")?.0),
            _ => None,
        };
        let Some(hold) = &mut self.focus_hold else {
            return Ok(());
        };
        match hold.tick(tracking, lens, Instant::now()) {
            Some(Act::Lock(at)) => {
                self.camera_set(CameraControl_Focus.0, at, CameraControl_Flags_Manual.0, "holding the camera's focus")?;
                self.focus = Focus::Locked { at };
            }
            Some(Act::Release) => {
                let Focus::Locked { at } = self.focus else { unreachable!("only a held focus is released") };
                self.camera_set(CameraControl_Focus.0, at, CameraControl_Flags_Auto.0, "handing the focus back to autofocus")?;
                self.focus = Focus::Auto;
            }
            None => {}
        }
        Ok(())
    }
}

impl Camera {
    /// Puts the camera's settings back and lets the camera go, as the drop does, but hands a
    /// failure back instead of panicking.
    pub fn close(mut self) -> Result<(), Error> {
        self.shut()
    }

    /// Does nothing once done: the reader slot is empty from the first call on.
    fn shut(&mut self) -> Result<(), Error> {
        // Taken out first, so the callback asks for nothing after the flush, and so the
        // callback no longer holds the reader that holds it.
        let Some(reader) = self.reader.lock().expect("the camera's reader slot").take() else {
            return Ok(());
        };
        // Each step is tried whatever the one before did, so a camera whose settings will
        // not go back is still flushed and let go.
        // With no request out there is nothing to cancel, and a reader whose stream failed
        // answers a flush with that failure. A failure not yet read means none is out.
        if self.asking {
            while let Ok(e) = self.events.try_recv() {
                if matches!(e, Event::Failed(_) | Event::EndOfStream) {
                    self.asking = false;
                }
            }
        }
        let flushed = if self.asking { self.flush(&reader) } else { Ok(()) };
        let put_back = self.put_back();
        let released = unsafe { self.source.Shutdown().context("closing the camera").and_then(|()| self.activate.ShutdownObject().context("releasing the camera")) };
        both(both(flushed, put_back), released)
    }

    fn flush(&self, reader: &IMFSourceReader) -> Result<(), Error> {
        // An asynchronous reader must have no request out when it is released. A flush
        // cancels the one that is, and is answered once that is done.
        if let Err(e) = unsafe { reader.Flush(STREAM) } {
            // A stream that failed since the caller looked answers the flush with that
            // failure, and then no request is out. Its event comes from the reader's own
            // thread, so it is waited for.
            let deadline = Instant::now() + FAILED_EVENT_WAIT;
            while let Ok(event) = self.events.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
                if matches!(event, Event::Failed(_) | Event::EndOfStream) {
                    return Ok(());
                }
            }
            return Err(e).context("flushing the camera's reader");
        }
        let deadline = Instant::now() + FLUSH_WAIT;
        loop {
            match self.events.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
                Ok(Event::Flushed) => return Ok(()),
                Ok(_) => {}
                Err(RecvTimeoutError::Timeout) => return Err(Error::Flush(FLUSH_WAIT)),
                Err(RecvTimeoutError::Disconnected) => unreachable!("the reader holds the callback until it is released"),
            }
        }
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

/// The error of a step that failed, joined with the clean-up's when that failed too.
fn and_then_failed(first: Error, cleaned_up: Result<(), Error>) -> Error {
    match cleaned_up {
        Ok(()) => first,
        Err(then) => Error::Both { first: Box::new(first), then: Box::new(then) },
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        self.shut().expect("closing the camera");
    }
}

/// Ok(None) for a control or interface the camera does not have; any other failure is an
/// error.
fn supported<T>(r: windows::core::Result<T>, what: &'static str) -> Result<Option<T>, Error> {
    // E_PROP_ID_UNSUPPORTED and E_PROP_SET_UNSUPPORTED are these Win32 codes as HRESULTs.
    const UNSUPPORTED: [HRESULT; 4] = [E_NOINTERFACE, E_NOTIMPL, HRESULT(0x8007_0490_u32 as i32), HRESULT(0x8007_0492_u32 as i32)];
    match r {
        Ok(v) => Ok(Some(v)),
        Err(e) if UNSUPPORTED.contains(&e.code()) => Ok(None),
        Err(source) => Err(Error::Windows { what, source }),
    }
}

/// Reads (KSPROPERTY_TYPE_GET) or writes (KSPROPERTY_TYPE_SET) the camera's auto exposure
/// priority: the value it holds after the call.
fn exposure_priority(source: &IMFMediaSource, request: u32, value: i32, flags: u32) -> windows::core::Result<i32> {
    let ks: IKsControl = source.cast()?;
    let mut prop = KSPROPERTY_CAMERACONTROL_S {
        Property: KSIDENTIFIER {
            Anonymous: KSIDENTIFIER_0 {
                Anonymous: KSIDENTIFIER_0_0 {
                    Set: PROPSETID_VIDCAP_CAMERACONTROL,
                    Id: KSPROPERTY_CAMERACONTROL_AUTO_EXPOSURE_PRIORITY.0 as u32,
                    Flags: request,
                },
            },
        },
        Value: value,
        Flags: flags,
        Capabilities: 0,
    };
    let size = std::mem::size_of::<KSPROPERTY_CAMERACONTROL_S>() as u32;
    let mut returned = 0u32;
    let p = &mut prop as *mut KSPROPERTY_CAMERACONTROL_S;
    unsafe { ks.KsProperty(p as *const KSIDENTIFIER, size, p as *mut _, size, &mut returned) }?;
    Ok(prop.Value)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_failed_step_keeps_its_error_and_gains_the_clean_up_s_when_that_fails_too() {
        let alone = and_then_failed(Error::Text("the camera's name"), Ok(()));
        assert_eq!(alone.to_string(), "the camera's name: not UTF-16");
        let both = and_then_failed(Error::Text("the camera's name"), Err(Error::Flush(Duration::from_secs(2))));
        assert_eq!(both.to_string(), "the camera's name: not UTF-16, and then the camera's reader did not finish its flush within 2s");
    }

    #[test]
    fn a_subtype_is_named_by_its_fourcc() {
        assert_eq!(fourcc(MFVideoFormat_YUY2), "YUY2");
        assert_eq!(fourcc(MFVideoFormat_MJPG), "MJPG");
        assert_eq!(fourcc(MFVideoFormat_NV12), "NV12");
        assert_eq!(fourcc(MFVideoFormat_RGB32), format!("{MFVideoFormat_RGB32:?}"));
    }
}
