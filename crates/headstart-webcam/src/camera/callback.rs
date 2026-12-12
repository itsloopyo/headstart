// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The source reader's callback: what Media Foundation's threads do with each of the
//! reader's answers, and how the unusual ones are logged.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::Sender;
use std::sync::{Arc, Mutex, OnceLock};

use headstart_camera::{share::Frame, tap::Tap};
use windows::core::{implement, Interface, Ref, HRESULT};
use windows::Win32::Media::MediaFoundation::*;

use crate::log::Log;

pub(super) const STREAM: u32 = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;

pub(super) enum Event {
    Frame { luma: Vec<u8>, device_ns: i64, arrival_ns: i64 },
    /// A stream tick or a gap: an answer with no picture.
    Empty,
    EndOfStream,
    Failed(windows::core::Error),
    Flushed,
}

#[derive(Clone, Copy)]
pub(super) struct Geometry {
    pub(super) width: usize,
    pub(super) height: usize,
    pub(super) stride: usize,
}

/// The source reader's answers, copied out on Media Foundation's thread and sent on. Each
/// answer with or without a picture asks for the next, so one request is always out and
/// Media Foundation hands each frame over as it arrives.
#[implement(IMFSourceReaderCallback)]
struct Callback {
    events: Sender<Event>,
    /// Known once the reader has its output format, which is after it is made with this.
    geometry: Arc<OnceLock<Geometry>>,
    /// Set once the reader made with this callback exists.
    reader: Arc<Mutex<Option<IMFSourceReader>>>,
    /// The camera's name, for the log.
    name: String,
    log: Log,
    /// Frame buffers the camera's reads are done with, for the next frames.
    spare: Arc<Mutex<Vec<Vec<u8>>>>,
    /// The last answer that was not a plain picture, as flags and whether it had a picture,
    /// and how many more like it came after it was logged.
    unusual: Mutex<Option<((u32, bool), u64)>>,
    /// Where whole pictures go for other apps to see, while one is looking.
    shared: Arc<Tap<Frame>>,
    /// Set once a picture could not be shared, which is logged the first time.
    unshared: AtomicBool,
}

/// The callback for a reader that is put in `reader` once it is made, sending its answers
/// to `events` and its pictures, where another app looks at them, to `shared`.
pub(super) fn reader_callback(
    events: Sender<Event>,
    geometry: Arc<OnceLock<Geometry>>,
    reader: Arc<Mutex<Option<IMFSourceReader>>>,
    name: String,
    log: Log,
    spare: Arc<Mutex<Vec<Vec<u8>>>>,
    shared: Arc<Tap<Frame>>,
) -> IMFSourceReaderCallback {
    Callback { events, geometry, reader, name, log, spare, unusual: Mutex::new(None), shared, unshared: AtomicBool::new(false) }.into()
}

impl Callback {
    /// Logs an answer that is not a plain picture, or for a plain one, how many more of the
    /// last unusual answer came: a stalled reader can answer the same way at every ask.
    fn note_answer(&self, status: HRESULT, flags: u32, picture: bool) {
        let what = if picture { "a picture" } else { "no picture" };
        if status.is_err() {
            self.log.line(format_args!("{}: the reader failed, {}, with {what} and flags {}", self.name, hresult(status), reader_flags(flags)));
            return;
        }
        let key = (flags, picture);
        let mut unusual = self.unusual.lock().expect("the camera's last unusual answer");
        if flags == 0 && picture {
            self.report_repeats(&mut unusual);
            return;
        }
        match unusual.as_mut() {
            Some((last, repeats)) if *last == key => *repeats += 1,
            _ => {
                self.report_repeats(&mut unusual);
                self.log.line(format_args!("{}: the reader answered with {what} and flags {}", self.name, reader_flags(flags)));
                *unusual = Some((key, 0));
            }
        }
    }

    fn report_repeats(&self, unusual: &mut Option<((u32, bool), u64)>) {
        if let Some(((flags, picture), repeats)) = unusual.take().filter(|(_, n)| *n > 0) {
            let what = if picture { "a picture" } else { "no picture" };
            self.log.line(format_args!("{}: {repeats} more answers came with {what} and flags {}", self.name, reader_flags(flags)));
        }
    }

    fn send(&self, e: Event) {
        // The receiver goes with the Camera; an answer that arrives after it has nobody
        // left to read it.
        let _ = self.events.send(e);
    }

    /// Leaves a whole picture for other apps, after the tracker has its own and the next is
    /// asked for.
    fn share(&self, sample: &IMFSample) {
        let g = *self.geometry.get().expect("the geometry is set before the first read");
        // SAFETY: copy_whole writes within the frame it is given.
        if let Err(e) = self.shared.offer(|frame| unsafe { copy_whole(sample, g, frame) }) {
            if !self.unshared.swap(true, Ordering::Relaxed) {
                self.log.line(format_args!("{}: copying a picture out for other apps failed: {e}", self.name));
            }
        }
    }

    fn ask(&self) {
        // Held across the call: the drop's take waits for a request going out, and its
        // flush then cancels it.
        let reader = self.reader.lock().expect("the camera's reader slot");
        if let Some(reader) = reader.as_ref() {
            if let Err(e) = request(reader) {
                self.send(Event::Failed(e));
            }
        }
    }
}

pub(super) fn request(reader: &IMFSourceReader) -> windows::core::Result<()> {
    unsafe { reader.ReadSample(STREAM, 0, None, None, None, None) }
}

impl IMFSourceReaderCallback_Impl for Callback_Impl {
    fn OnReadSample(&self, status: HRESULT, _stream: u32, flags: u32, timestamp: i64, sample: Ref<'_, IMFSample>) -> windows::core::Result<()> {
        let arrival_ns = headshot_ort::now_ns();
        self.note_answer(status, flags, sample.as_ref().is_some());
        let event = if let Err(e) = status.ok() {
            Event::Failed(e)
        } else if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
            Event::EndOfStream
        } else if let Some(sample) = sample.as_ref() {
            let g = *self.geometry.get().expect("the geometry is set before the first read");
            let buffer = self.spare.lock().expect("the camera's spare frame buffers").pop().unwrap_or_default();
            match unsafe { copy_luma(sample, g, buffer) } {
                Ok(luma) => Event::Frame { luma, device_ns: timestamp * 100, arrival_ns },
                Err(e) => {
                    self.log.line(format_args!("{}: copying a picture out failed: {e}", self.name));
                    Event::Failed(e)
                }
            }
        } else {
            Event::Empty
        };
        let more = matches!(event, Event::Frame { .. } | Event::Empty);
        self.send(event);
        if more {
            self.ask();
            if let Some(sample) = sample.as_ref() {
                self.share(sample);
            }
        }
        Ok(())
    }

    fn OnFlush(&self, _stream: u32) -> windows::core::Result<()> {
        // A stall that ends in a reopen brings no later answer to report its repeats.
        self.report_repeats(&mut self.unusual.lock().expect("the camera's last unusual answer"));
        self.send(Event::Flushed);
        Ok(())
    }

    fn OnEvent(&self, stream: u32, event: Ref<'_, IMFMediaEvent>) -> windows::core::Result<()> {
        let Some(event) = event.as_ref() else {
            self.log.line(format_args!("{}: Media Foundation sent stream {stream:#x} an empty event", self.name));
            return Ok(());
        };
        let kind = match unsafe { event.GetType() } {
            Ok(t) => event_name(t),
            Err(e) => format!("of a type it would not give ({e})"),
        };
        let status = match unsafe { event.GetStatus() } {
            Ok(hr) => hresult(hr),
            Err(e) => format!("a status it would not give ({e})"),
        };
        self.log.line(format_args!("{}: Media Foundation event {kind} on stream {stream:#x}, status {status}", self.name));
        Ok(())
    }
}

fn hresult(hr: HRESULT) -> String {
    if hr.is_ok() {
        format!("{:#010x}", hr.0 as u32)
    } else {
        format!("{:#010x} ({})", hr.0 as u32, hr.message())
    }
}

fn event_name(t: u32) -> String {
    let known = [
        (MEError, "MEError"),
        (MEExtendedType, "MEExtendedType"),
        (MENonFatalError, "MENonFatalError"),
        (MESourceCharacteristicsChanged, "MESourceCharacteristicsChanged"),
        (MEStreamThinMode, "MEStreamThinMode"),
        (MEStreamFormatChanged, "MEStreamFormatChanged"),
        (MEQualityNotify, "MEQualityNotify"),
        (MEVideoCaptureDeviceRemoved, "MEVideoCaptureDeviceRemoved"),
        (MEVideoCaptureDevicePreempted, "MEVideoCaptureDevicePreempted"),
    ];
    match known.iter().find(|(k, _)| k.0 as u32 == t) {
        Some((_, name)) => format!("{name} ({t})"),
        None => format!("{t}"),
    }
}

/// The source reader's flags by name, as "0x104 STREAMTICK NEWSTREAM".
fn reader_flags(flags: u32) -> String {
    let known = [
        (MF_SOURCE_READERF_ERROR, "ERROR"),
        (MF_SOURCE_READERF_ENDOFSTREAM, "ENDOFSTREAM"),
        (MF_SOURCE_READERF_NEWSTREAM, "NEWSTREAM"),
        (MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED, "NATIVEMEDIATYPECHANGED"),
        (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED, "CURRENTMEDIATYPECHANGED"),
        (MF_SOURCE_READERF_STREAMTICK, "STREAMTICK"),
        (MF_SOURCE_READERF_ALLEFFECTSREMOVED, "ALLEFFECTSREMOVED"),
    ];
    let mut out = format!("{flags:#x}");
    for (flag, name) in known {
        if flags & flag.0 as u32 != 0 {
            out.push(' ');
            out.push_str(name);
        }
    }
    out
}

/// The NV12 sample's luma plane, width x height, tightly packed, written over `luma`.
unsafe fn copy_luma(sample: &IMFSample, g: Geometry, mut luma: Vec<u8>) -> windows::core::Result<Vec<u8>> {
    let (w, h) = (g.width, g.height);
    luma.resize(w * h, 0);
    unsafe {
        let buffer = sample.GetBufferByIndex(0)?;
        if let Ok(b2) = buffer.cast::<IMF2DBuffer>() {
            // The size was fixed when the camera opened; a camera that changes format
            // mid-stream hands over a smaller picture, which must not be read past its end.
            let held = b2.GetContiguousLength()? as usize;
            let mut scan0 = std::ptr::null_mut();
            let mut pitch = 0i32;
            b2.Lock2D(&mut scan0, &mut pitch)?;
            let row = pitch.unsigned_abs() as usize;
            if row < w || row * (h - 1) + w > held {
                b2.Unlock2D()?;
                return Err(MF_E_BUFFERTOOSMALL.into());
            }
            for row in 0..h {
                let src = scan0.offset(row as isize * pitch as isize);
                std::ptr::copy_nonoverlapping(src, luma.as_mut_ptr().add(row * w), w);
            }
            b2.Unlock2D()?;
        } else {
            let mut p = std::ptr::null_mut();
            let mut len = 0u32;
            buffer.Lock(&mut p, None, Some(&mut len))?;
            let need = g.stride * (h - 1) + w;
            if (len as usize) < need {
                buffer.Unlock()?;
                return Err(MF_E_BUFFERTOOSMALL.into());
            }
            for row in 0..h {
                std::ptr::copy_nonoverlapping(p.add(row * g.stride), luma.as_mut_ptr().add(row * w), w);
            }
            buffer.Unlock()?;
        }
    }
    Ok(luma)
}

/// The whole NV12 sample, tightly packed, written over `frame`.
unsafe fn copy_whole(sample: &IMFSample, g: Geometry, frame: &mut Vec<u8>) -> windows::core::Result<()> {
    let (w, h) = (g.width, g.height);
    let rows = h + h / 2;
    frame.resize(w * rows, 0);
    unsafe {
        let buffer = sample.GetBufferByIndex(0)?;
        if let Ok(b2) = buffer.cast::<IMF2DBuffer>() {
            // Its own packing finds the colour, which an aligned buffer keeps further down than
            // the picture's height.
            if b2.GetContiguousLength()? as usize != frame.len() {
                return Err(MF_E_BUFFERTOOSMALL.into());
            }
            return b2.ContiguousCopyTo(frame);
        }
        let mut p = std::ptr::null_mut();
        let mut len = 0u32;
        buffer.Lock(&mut p, None, Some(&mut len))?;
        let whole = len as usize >= g.stride * (rows - 1) + w;
        if whole {
            for row in 0..rows {
                std::ptr::copy_nonoverlapping(p.add(row * g.stride), frame.as_mut_ptr().add(row * w), w);
            }
        }
        buffer.Unlock()?;
        if whole { Ok(()) } else { Err(MF_E_BUFFERTOOSMALL.into()) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_picture_smaller_than_the_format_the_camera_opened_with_is_refused() {
        let _mf = crate::camera::MfThread::init().unwrap();
        unsafe {
            let sample = MFCreateSample().unwrap();
            let buffer = MFCreate2DMediaBuffer(64, 48, MFVideoFormat_NV12.data1, false).unwrap();
            sample.AddBuffer(&buffer).unwrap();
            let opened_as = Geometry { width: 128, height: 96, stride: 128 };
            assert_eq!(copy_luma(&sample, opened_as, Vec::new()).unwrap_err().code(), MF_E_BUFFERTOOSMALL);
            let as_sent = Geometry { width: 64, height: 48, stride: 64 };
            assert_eq!(copy_luma(&sample, as_sent, Vec::new()).unwrap().len(), 64 * 48);
            // The same area, wider and shorter: its rows are not where the opened format's are.
            let wide = MFCreateSample().unwrap();
            wide.AddBuffer(&MFCreate2DMediaBuffer(256, 48, MFVideoFormat_NV12.data1, false).unwrap()).unwrap();
            assert_eq!(copy_luma(&wide, opened_as, Vec::new()).unwrap_err().code(), MF_E_BUFFERTOOSMALL);
        }
    }

    #[test]
    fn a_shared_picture_has_its_colour_whichever_buffer_it_comes_in() {
        let _mf = crate::camera::MfThread::init().unwrap();
        let g = Geometry { width: 64, height: 48, stride: 64 };
        let want: Vec<u8> = (0..64 * 72).map(|n| (n % 251) as u8).collect();
        unsafe {
            let (two_d, plain) = (MFCreateSample().unwrap(), MFCreateSample().unwrap());
            let buffer = MFCreate2DMediaBuffer(64, 48, MFVideoFormat_NV12.data1, false).unwrap();
            buffer.cast::<IMF2DBuffer2>().unwrap().ContiguousCopyFrom(&want).unwrap();
            two_d.AddBuffer(&buffer).unwrap();
            let buffer = MFCreateMemoryBuffer(want.len() as u32).unwrap();
            let mut p = std::ptr::null_mut();
            buffer.Lock(&mut p, None, None).unwrap();
            std::ptr::copy_nonoverlapping(want.as_ptr(), p, want.len());
            buffer.Unlock().unwrap();
            buffer.SetCurrentLength(want.len() as u32).unwrap();
            plain.AddBuffer(&buffer).unwrap();
            for sample in [two_d, plain] {
                let mut frame = vec![7; 3];
                copy_whole(&sample, g, &mut frame).unwrap();
                assert!(frame == want);
                let larger = Geometry { width: 128, height: 96, stride: 128 };
                assert_eq!(copy_whole(&sample, larger, &mut frame).unwrap_err().code(), MF_E_BUFFERTOOSMALL);
            }
        }
    }
}
