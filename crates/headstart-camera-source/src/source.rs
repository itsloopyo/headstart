// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera as Media Foundation sees it: a live source with one stream of NV12 pictures.
//! Each request for a sample gets the next frame that comes. While none comes (HeadStart has
//! not connected, or its webcam stalled) the last one, or a black one, goes out every
//! [`REPEAT_AFTER`], so that a viewer's read always ends.

use std::collections::VecDeque;
use std::ffi::c_void;
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_camera::wire::Shape;
use windows::Win32::Foundation::{ERROR_SET_NOT_FOUND, E_INVALIDARG, E_POINTER, E_UNEXPECTED, S_OK};
use windows::Win32::Media::KernelStreaming::{IKsControl, IKsControl_Impl, KSCAMERAPROFILE_Legacy, KSIDENTIFIER, PINNAME_VIDEO_CAPTURE};
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows_core::{implement, IUnknown, IUnknownImpl, Interface, Ref, GUID, HRESULT};

use crate::pipe::{Got, Handle, Pipe};
use crate::{lock, Live};

const REPEAT_AFTER: Duration = Duration::from_millis(500);
/// Between tries to reach HeadStart's pipe while a viewer looks on.
const CONNECT_AGAIN: Duration = Duration::from_millis(100);
/// Sample requests kept. The camera service has a few out at once.
const MOST_REQUESTS: usize = 64;
const STREAM_ID: u32 = 0;

fn missing() -> windows_core::Error {
    E_UNEXPECTED.into()
}

fn attributes(size: u32) -> windows_core::Result<IMFAttributes> {
    let mut out = None;
    // SAFETY: writes one interface pointer.
    unsafe { MFCreateAttributes(&mut out, size)? };
    out.ok_or_else(missing)
}

fn media_type(shape: Shape) -> windows_core::Result<IMFMediaType> {
    let pair = |a: u32, b: u32| u64::from(a) << 32 | u64::from(b);
    let len = shape.frame_len() as u32;
    let bits_per_second = u64::from(len) * 8 * u64::from(shape.fps.0) / u64::from(shape.fps.1);
    // SAFETY: calls on an interface made here.
    unsafe {
        let t = MFCreateMediaType()?;
        t.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
        t.SetGUID(&MF_MT_SUBTYPE, &MFVideoFormat_NV12)?;
        t.SetUINT64(&MF_MT_FRAME_SIZE, pair(shape.width, shape.height))?;
        t.SetUINT64(&MF_MT_FRAME_RATE, pair(shape.fps.0, shape.fps.1))?;
        t.SetUINT64(&MF_MT_PIXEL_ASPECT_RATIO, pair(1, 1))?;
        t.SetUINT32(&MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive.0 as u32)?;
        t.SetUINT32(&MF_MT_ALL_SAMPLES_INDEPENDENT, 1)?;
        t.SetUINT32(&MF_MT_FIXED_SIZE_SAMPLES, 1)?;
        t.SetUINT32(&MF_MT_SAMPLE_SIZE, len)?;
        t.SetUINT32(&MF_MT_DEFAULT_STRIDE, shape.width)?;
        t.SetUINT32(&MF_MT_AVG_BITRATE, bits_per_second.min(u64::from(u32::MAX)) as u32)?;
        Ok(t)
    }
}

/// What the camera service wants to know of a stream, on its descriptor and its attributes both.
fn describe_stream(a: &IMFAttributes) -> windows_core::Result<()> {
    // SAFETY: calls on the caller's interface.
    unsafe {
        a.SetGUID(&MF_DEVICESTREAM_STREAM_CATEGORY, &PINNAME_VIDEO_CAPTURE)?;
        a.SetUINT32(&MF_DEVICESTREAM_STREAM_ID, STREAM_ID)?;
        a.SetUINT32(&MF_DEVICESTREAM_FRAMESERVER_SHARED, 1)?;
        a.SetUINT32(&MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color.0 as u32)
    }
}

pub(crate) fn create(shape: Shape, pipe: String) -> windows_core::Result<IMFMediaSourceEx> {
    // SAFETY: makes Media Foundation objects and calls them.
    unsafe {
        let nv12 = media_type(shape)?;
        let descriptor = MFCreateStreamDescriptor(STREAM_ID, &[Some(nv12.clone())])?;
        descriptor.GetMediaTypeHandler()?.SetCurrentMediaType(&nv12)?;
        describe_stream(&descriptor.cast()?)?;
        let stream_attributes = attributes(4)?;
        describe_stream(&stream_attributes)?;

        let source_attributes = attributes(1)?;
        let profiles = MFCreateSensorProfileCollection()?;
        let legacy = MFCreateSensorProfile(&KSCAMERAPROFILE_Legacy, 0, windows_core::PCWSTR::null())?;
        legacy.AddProfileFilter(STREAM_ID, windows_core::w!("((RES==;FRT<=240,1;SUT==))"))?;
        profiles.AddProfile(&legacy)?;
        source_attributes.SetUnknown(&MF_DEVICEMFT_SENSORPROFILE_COLLECTION, &profiles)?;

        let presentation = MFCreatePresentationDescriptor(Some(&[Some(descriptor.clone())]))?;
        presentation.SelectStream(0)?;
        Ok(Source {
            events: MFCreateEventQueue()?,
            presentation,
            source_attributes,
            stream_attributes,
            descriptor,
            shape,
            pipe,
            state: Mutex::new(State::default()),
            _live: Live::new(),
        }
        .into())
    }
}

#[derive(Default)]
struct State {
    stream: Option<(IMFMediaStream2, Arc<Feed>)>,
    shut: bool,
}

#[implement(IMFMediaSourceEx, IMFGetService, IKsControl, IMFSampleAllocatorControl)]
pub(crate) struct Source {
    events: IMFMediaEventQueue,
    presentation: IMFPresentationDescriptor,
    source_attributes: IMFAttributes,
    stream_attributes: IMFAttributes,
    descriptor: IMFStreamDescriptor,
    shape: Shape,
    pipe: String,
    state: Mutex<State>,
    _live: Live,
}

impl Source {
    fn state(&self) -> windows_core::Result<std::sync::MutexGuard<'_, State>> {
        let state = lock(&self.state);
        if state.shut {
            return Err(MF_E_SHUTDOWN.into());
        }
        Ok(state)
    }

    /// An error once it is shut down.
    fn alive(&self) -> windows_core::Result<()> {
        self.state().map(drop)
    }

    fn queue(&self) -> &IMFMediaEventQueue {
        &self.events
    }
}

fn post(queue: &IMFMediaEventQueue, met: MF_EVENT_TYPE) -> windows_core::Result<()> {
    // SAFETY: reads a clock and calls an interface the caller holds, which copies the value.
    unsafe { queue.QueueEventParamVar(met.0 as u32, &GUID::zeroed(), S_OK, &PROPVARIANT::from(MFGetSystemTime())) }
}

macro_rules! event_generator {
    ($outer:ty) => {
        // SAFETY (each): the caller's arguments, passed on to Media Foundation's queue. GetEvent
        // waits, so no lock of this object's is held.
        impl IMFMediaEventGenerator_Impl for $outer {
            fn GetEvent(&self, flags: MEDIA_EVENT_GENERATOR_GET_EVENT_FLAGS) -> windows_core::Result<IMFMediaEvent> {
                unsafe { self.queue().GetEvent(flags.0) }
            }

            fn BeginGetEvent(&self, callback: Ref<IMFAsyncCallback>, state: Ref<IUnknown>) -> windows_core::Result<()> {
                unsafe { self.queue().BeginGetEvent(callback.as_ref(), state.as_ref()) }
            }

            fn EndGetEvent(&self, result: Ref<IMFAsyncResult>) -> windows_core::Result<IMFMediaEvent> {
                unsafe { self.queue().EndGetEvent(result.as_ref()) }
            }

            fn QueueEvent(&self, met: u32, extended: *const GUID, status: HRESULT, value: *const PROPVARIANT) -> windows_core::Result<()> {
                unsafe { self.queue().QueueEventParamVar(met, extended, status, value) }
            }
        }
    };
}

event_generator!(Source_Impl);
event_generator!(Stream_Impl);

impl IMFMediaSource_Impl for Source_Impl {
    fn GetCharacteristics(&self) -> windows_core::Result<u32> {
        self.alive()?;
        Ok(MFMEDIASOURCE_IS_LIVE.0 as u32)
    }

    fn CreatePresentationDescriptor(&self) -> windows_core::Result<IMFPresentationDescriptor> {
        self.alive()?;
        // SAFETY: a call on an interface this holds.
        unsafe { self.presentation.Clone() }
    }

    fn Start(&self, descriptor: Ref<IMFPresentationDescriptor>, time_format: *const GUID, position: *const PROPVARIANT) -> windows_core::Result<()> {
        let chosen = descriptor.as_ref().ok_or(E_POINTER)?;
        if position.is_null() {
            return Err(E_POINTER.into());
        }
        // SAFETY: not null, so the caller's GUID.
        if !time_format.is_null() && unsafe { *time_format } != GUID::zeroed() {
            return Err(MF_E_UNSUPPORTED_TIME_FORMAT.into());
        }
        let mut state = self.state()?;
        let mut selected = false.into();
        let mut stream = None;
        // SAFETY: calls on the caller's interface, which writes the two values.
        unsafe {
            if chosen.GetStreamDescriptorCount()? != 1 {
                return Err(E_INVALIDARG.into());
            }
            chosen.GetStreamDescriptorByIndex(0, &mut selected, &mut stream)?;
        }
        if !selected.as_bool() {
            return Err(MF_E_INVALIDREQUEST.into());
        }
        let met = if state.stream.is_some() { MEUpdatedStream } else { MENewStream };
        if state.stream.is_none() {
            // SAFETY: makes a queue.
            let feed = Arc::new(Feed { events: unsafe { MFCreateEventQueue()? }, shape: self.shape, pipe: self.pipe.clone(), inner: Mutex::default(), reader: Mutex::default() });
            let made = Stream { feed: feed.clone(), source: self.to_interface::<IMFMediaSourceEx>().into(), descriptor: self.descriptor.clone(), _live: Live::new() };
            state.stream = Some((made.into(), feed));
        }
        let (stream, feed) = state.stream.as_ref().ok_or_else(missing)?;
        // SAFETY: a call on an interface this holds.
        unsafe { self.events.QueueEventParamUnk(met.0 as u32, &GUID::zeroed(), S_OK, stream)? };
        feed.start()?;
        post(&self.events, MESourceStarted)?;
        post(&feed.events, MEStreamStarted)
    }

    fn Stop(&self) -> windows_core::Result<()> {
        let state = self.state()?;
        if let Some((_, feed)) = &state.stream {
            // No sample follows the events below.
            feed.stop();
            post(&feed.events, MEStreamStopped)?;
        }
        post(&self.events, MESourceStopped)
    }

    fn Pause(&self) -> windows_core::Result<()> {
        Err(MF_E_INVALID_STATE_TRANSITION.into())
    }

    fn Shutdown(&self) -> windows_core::Result<()> {
        let stream = {
            let mut state = self.state()?;
            state.shut = true;
            state.stream.take()
        };
        // SAFETY: calls on interfaces this holds.
        unsafe {
            if let Some((_, feed)) = &stream {
                feed.shut();
                feed.events.Shutdown()?;
            }
            self.events.Shutdown()
        }
    }
}

impl IMFMediaSourceEx_Impl for Source_Impl {
    fn GetSourceAttributes(&self) -> windows_core::Result<IMFAttributes> {
        self.alive()?;
        Ok(self.source_attributes.clone())
    }

    fn GetStreamAttributes(&self, id: u32) -> windows_core::Result<IMFAttributes> {
        self.alive()?;
        if id != STREAM_ID {
            return Err(MF_E_INVALIDSTREAMNUMBER.into());
        }
        Ok(self.stream_attributes.clone())
    }

    fn SetD3DManager(&self, _manager: Ref<IUnknown>) -> windows_core::Result<()> {
        // The frames stay in main memory.
        self.alive()
    }
}

impl IMFGetService_Impl for Source_Impl {
    fn GetService(&self, _service: *const GUID, _riid: *const GUID, object: *mut *mut c_void) -> windows_core::Result<()> {
        if object.is_null() {
            return Err(E_POINTER.into());
        }
        // SAFETY: checked not null.
        unsafe { *object = std::ptr::null_mut() };
        Err(MF_E_UNSUPPORTED_SERVICE.into())
    }
}

impl IMFSampleAllocatorControl_Impl for Source_Impl {
    fn SetDefaultAllocator(&self, _stream: u32, _allocator: Ref<IUnknown>) -> windows_core::Result<()> {
        Ok(())
    }

    fn GetAllocatorUsage(&self, stream: u32, input: *mut u32, usage: *mut MFSampleAllocatorUsage) -> windows_core::Result<()> {
        if input.is_null() || usage.is_null() {
            return Err(E_POINTER.into());
        }
        if stream != STREAM_ID {
            return Err(MF_E_INVALIDSTREAMNUMBER.into());
        }
        // SAFETY: checked not null.
        unsafe {
            *input = STREAM_ID;
            *usage = MFSampleAllocatorUsage_UsesCustomAllocator;
        }
        Ok(())
    }
}

/// This camera has no controls: what the camera service takes as "not supported".
fn no_control() -> windows_core::Result<()> {
    Err(ERROR_SET_NOT_FOUND.into())
}

macro_rules! no_ks_control {
    ($outer:ty) => {
        impl IKsControl_Impl for $outer {
            fn KsProperty(&self, _p: *const KSIDENTIFIER, _pl: u32, _d: *mut c_void, _dl: u32, _r: *mut u32) -> windows_core::Result<()> {
                no_control()
            }

            fn KsMethod(&self, _m: *const KSIDENTIFIER, _ml: u32, _d: *mut c_void, _dl: u32, _r: *mut u32) -> windows_core::Result<()> {
                no_control()
            }

            fn KsEvent(&self, _e: *const KSIDENTIFIER, _el: u32, _d: *mut c_void, _dl: u32, _r: *mut u32) -> windows_core::Result<()> {
                no_control()
            }
        }
    };
}

no_ks_control!(Source_Impl);
no_ks_control!(Stream_Impl);

/// What the stream object and the thread that reads the pipe share.
struct Feed {
    events: IMFMediaEventQueue,
    shape: Shape,
    pipe: String,
    inner: Mutex<Inner>,
    /// Locked before `inner`, and never by the reader's own thread, which its end waits for.
    reader: Mutex<Reader>,
}

#[derive(Default)]
enum Reader {
    #[default]
    Stopped,
    Running(Running),
    Shut,
}

// SAFETY: Media Foundation's event queue and the requests' tokens are free-threaded.
unsafe impl Send for Feed {}
// SAFETY: as above.
unsafe impl Sync for Feed {}

#[derive(Default)]
struct Inner {
    running: bool,
    paused: bool,
    /// Requests not answered yet, each with the token to hand back.
    requests: VecDeque<Option<IUnknown>>,
    /// The last frame, empty before the first.
    last: Vec<u8>,
    /// It has not gone out.
    fresh: bool,
    /// When a sample last went out, or the stream started.
    sent: Option<Instant>,
}

impl Feed {
    /// The camera service starts a stream through the source or through the stream's own state,
    /// and may do both.
    fn start(self: &Arc<Self>) -> windows_core::Result<()> {
        let mut reader = lock(&self.reader);
        match *reader {
            Reader::Shut => return Err(MF_E_SHUTDOWN.into()),
            Reader::Running(ref running) if running.reading() => lock(&self.inner).paused = false,
            Reader::Running(_) | Reader::Stopped => {
                // One that failed goes first: its drop resets what the next one starts with.
                *reader = Reader::Stopped;
                *reader = Reader::Running(Running::start(self.clone())?);
            }
        }
        Ok(())
    }

    /// The reading thread has ended once this returns.
    fn stop(&self) {
        let mut reader = lock(&self.reader);
        if matches!(*reader, Reader::Running(_)) {
            *reader = Reader::Stopped;
        }
    }

    fn shut(&self) {
        *lock(&self.reader) = Reader::Shut;
    }

    fn pause(&self) -> windows_core::Result<()> {
        match *lock(&self.reader) {
            Reader::Shut => return Err(MF_E_SHUTDOWN.into()),
            Reader::Running(_) => lock(&self.inner).paused = true,
            Reader::Stopped => return Err(MF_E_INVALID_STATE_TRANSITION.into()),
        }
        Ok(())
    }

    fn sample(&self, frame: &[u8], token: Option<IUnknown>) -> windows_core::Result<IMFSample> {
        let width = self.shape.width as usize;
        let rows = self.shape.height as usize / 2 * 3;
        // SAFETY: the buffer is written within the length and pitch Media Foundation gives it,
        // which are checked first.
        unsafe {
            let buffer = MFCreate2DMediaBuffer(self.shape.width, self.shape.height, MFVideoFormat_NV12.data1, false)?;
            let image: IMF2DBuffer2 = buffer.cast()?;
            let (mut scan0, mut pitch, mut start, mut len) = (std::ptr::null_mut(), 0, std::ptr::null_mut(), 0);
            image.Lock2DSize(MF2DBuffer_LockFlags_Write, &mut scan0, &mut pitch, &mut start, &mut len)?;
            let fits = usize::try_from(pitch).is_ok_and(|pitch| pitch >= width && pitch * (rows - 1) + width <= len as usize);
            if fits {
                for (row, line) in frame.chunks_exact(width).take(rows).enumerate() {
                    std::ptr::copy_nonoverlapping(line.as_ptr(), scan0.add(row * pitch as usize), width);
                }
            }
            image.Unlock2D()?;
            if !fits {
                return Err(MF_E_BUFFERTOOSMALL.into());
            }
            buffer.SetCurrentLength(image.GetContiguousLength()?)?;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&buffer)?;
            sample.SetSampleTime(MFGetSystemTime())?;
            sample.SetSampleDuration((10_000_000 * u64::from(self.shape.fps.1) / u64::from(self.shape.fps.0)) as i64)?;
            if let Some(token) = token {
                sample.SetUnknown(&MFSampleExtension_Token, &token)?;
            }
            Ok(sample)
        }
    }

    /// Answers the oldest request, if there is one, with the last frame.
    fn answer(&self, inner: &mut Inner) -> windows_core::Result<()> {
        let Some(token) = inner.requests.pop_front() else { return Ok(()) };
        let sample = if inner.last.is_empty() { self.sample(&self.shape.black(), token)? } else { self.sample(&inner.last, token)? };
        inner.fresh = false;
        inner.sent = Some(Instant::now());
        // SAFETY: a call on an interface this holds.
        unsafe { self.events.QueueEventParamUnk(MEMediaSample.0 as u32, &GUID::zeroed(), S_OK, &sample) }
    }

    fn request(&self, token: Option<IUnknown>) -> windows_core::Result<()> {
        let mut inner = lock(&self.inner);
        if !inner.running || inner.paused {
            return Err(MF_E_INVALIDREQUEST.into());
        }
        if inner.requests.len() >= MOST_REQUESTS {
            return Err(MF_E_NOTACCEPTING.into());
        }
        inner.requests.push_back(token);
        if inner.fresh {
            self.answer(&mut inner)?;
        }
        Ok(())
    }

    /// Takes a new frame, leaving the last one's buffer in its place.
    fn frame(&self, frame: &mut Vec<u8>) -> windows_core::Result<()> {
        let mut inner = lock(&self.inner);
        std::mem::swap(&mut inner.last, frame);
        inner.fresh = true;
        self.answer(&mut inner)
    }

    fn repeat(&self) -> windows_core::Result<()> {
        let mut inner = lock(&self.inner);
        if inner.sent.is_some_and(|t| t.elapsed() >= REPEAT_AFTER) {
            self.answer(&mut inner)?;
        }
        Ok(())
    }

    /// Passes frames on until `stop` is set.
    fn run(&self, stop: &Handle) -> windows_core::Result<()> {
        let mut frame = Vec::new();
        while !stop.wait(Duration::ZERO) {
            // HeadStart may not serve the pipe yet, or any more.
            if let Ok(mut pipe) = Pipe::open(&self.pipe, self.shape) {
                while !stop.wait(Duration::ZERO) {
                    match pipe.read(&mut frame, stop, CONNECT_AGAIN) {
                        Ok(Got::Frame) => self.frame(&mut frame)?,
                        Ok(Got::Waiting) => {}
                        Err(_) => break,
                    }
                    self.repeat()?;
                }
            }
            self.repeat()?;
            stop.wait(CONNECT_AGAIN);
        }
        Ok(())
    }
}

/// The thread that reads the pipe. Dropped, it has ended.
struct Running {
    feed: Arc<Feed>,
    stop: Arc<Handle>,
    thread: Option<JoinHandle<()>>,
}

impl Running {
    fn start(feed: Arc<Feed>) -> windows_core::Result<Running> {
        let mut running = Running { feed, stop: Arc::new(Handle::event()?), thread: None };
        *lock(&running.feed.inner) = Inner { running: true, sent: Some(Instant::now()), ..Inner::default() };
        let (its_feed, its_stop) = (running.feed.clone(), running.stop.clone());
        let thread = std::thread::Builder::new().name("headstart-camera".into()).spawn(move || {
            if let Err(e) = its_feed.run(&its_stop) {
                // Ends the viewers' reads. The queue refuses it only once it is shut down.
                // SAFETY: a call on an interface the feed holds.
                let _ = unsafe { its_feed.events.QueueEventParamVar(MEError.0 as u32, &GUID::zeroed(), e.code(), &PROPVARIANT::default()) };
            }
        });
        running.thread = Some(thread.map_err(|_| missing())?);
        Ok(running)
    }

    /// False once its thread has failed.
    fn reading(&self) -> bool {
        self.thread.as_ref().is_some_and(|t| !t.is_finished())
    }
}

impl Drop for Running {
    fn drop(&mut self) {
        // (An event that is open can be set. One that could not would leave the thread running.)
        if self.stop.set().is_ok() {
            if let Some(t) = self.thread.take() {
                let _ = t.join();
            }
        }
        *lock(&self.feed.inner) = Inner::default();
    }
}

#[implement(IMFMediaStream2, IKsControl)]
struct Stream {
    feed: Arc<Feed>,
    /// It holds this in turn, until it is shut down.
    source: IMFMediaSource,
    descriptor: IMFStreamDescriptor,
    _live: Live,
}

impl Stream {
    fn queue(&self) -> &IMFMediaEventQueue {
        &self.feed.events
    }
}

impl IMFMediaStream_Impl for Stream_Impl {
    fn GetMediaSource(&self) -> windows_core::Result<IMFMediaSource> {
        Ok(self.source.clone())
    }

    fn GetStreamDescriptor(&self) -> windows_core::Result<IMFStreamDescriptor> {
        Ok(self.descriptor.clone())
    }

    fn RequestSample(&self, token: Ref<IUnknown>) -> windows_core::Result<()> {
        self.feed.request(token.cloned())
    }
}

impl IMFMediaStream2_Impl for Stream_Impl {
    fn SetStreamState(&self, value: MF_STREAM_STATE) -> windows_core::Result<()> {
        match value {
            MF_STREAM_STATE_RUNNING => self.feed.start(),
            MF_STREAM_STATE_PAUSED => self.feed.pause(),
            MF_STREAM_STATE_STOPPED => {
                self.feed.stop();
                Ok(())
            }
            _ => Err(MF_E_INVALID_STATE_TRANSITION.into()),
        }
    }

    fn GetStreamState(&self) -> windows_core::Result<MF_STREAM_STATE> {
        let inner = lock(&self.feed.inner);
        Ok(match (inner.running, inner.paused) {
            (false, _) => MF_STREAM_STATE_STOPPED,
            (true, true) => MF_STREAM_STATE_PAUSED,
            (true, false) => MF_STREAM_STATE_RUNNING,
        })
    }
}
