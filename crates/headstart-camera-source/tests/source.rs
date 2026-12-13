// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The media source in this process, read as a viewer reads a camera, with HeadStart's end of
//! the pipe or a hostile one behind it.

#![cfg(windows)]

use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_camera::tap::Tap;
use headstart_camera::windows::Server;
use headstart_camera::wire::{self, Shape, HEADER_LEN};
use headstart_camera_source::{DllCanUnloadNow, DllGetClassObject, SOURCE, SOURCE_PIPE, SOURCE_RATE, SOURCE_SIZE};
use windows::Win32::Foundation::{CloseHandle, HANDLE, S_FALSE, S_OK};
use windows::Win32::Media::KernelStreaming::IKsControl;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::Storage::FileSystem::{WriteFile, PIPE_ACCESS_OUTBOUND};
use windows::Win32::System::Com::{CoInitializeEx, IClassFactory, COINIT_MULTITHREADED};
use windows::Win32::System::Pipes::{ConnectNamedPipe, CreateNamedPipeW, DisconnectNamedPipe, PIPE_TYPE_BYTE};
use windows_core::{IUnknown, Interface, GUID, HSTRING};

/// Anyone here may read: these pipes live for a test, in one process.
const FOR_ANYONE: &str = "D:P(A;;0x00120089;;;WD)";
const STREAM: u32 = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;

fn shape() -> Shape {
    Shape::new(64, 48, (30, 1)).unwrap()
}

fn media_foundation() {
    unsafe {
        CoInitializeEx(None, COINIT_MULTITHREADED).ok().unwrap();
        MFStartup(MF_VERSION, MFSTARTUP_FULL).unwrap();
    }
}

fn activator(pipe: &str, shape: Shape) -> IMFActivate {
    unsafe {
        let mut raw = std::ptr::null_mut();
        DllGetClassObject(&SOURCE, &IClassFactory::IID, &mut raw).ok().unwrap();
        let activate: IMFActivate = IClassFactory::from_raw(raw).CreateInstance(None).unwrap();
        activate.SetString(&SOURCE_PIPE, &HSTRING::from(pipe)).unwrap();
        activate.SetUINT64(&SOURCE_SIZE, u64::from(shape.width) << 32 | u64::from(shape.height)).unwrap();
        activate.SetUINT64(&SOURCE_RATE, u64::from(shape.fps.0) << 32 | u64::from(shape.fps.1)).unwrap();
        activate
    }
}

struct Viewer {
    activate: IMFActivate,
    reader: IMFSourceReader,
}

impl Viewer {
    fn of(pipe: &str) -> Viewer {
        unsafe {
            let activate = activator(pipe, shape());
            let source: IMFMediaSource = activate.ActivateObject().unwrap();
            let reader = MFCreateSourceReaderFromMediaSource(&source, None).unwrap();
            Viewer { activate, reader }
        }
    }

    /// The next picture, its rows tightly packed.
    fn read(&self) -> Vec<u8> {
        unsafe {
            loop {
                let (mut flags, mut sample) = (0, None);
                self.reader.ReadSample(STREAM, 0, None, Some(&mut flags), None, Some(&mut sample)).unwrap();
                assert_eq!(flags & (MF_SOURCE_READERF_ERROR.0 | MF_SOURCE_READERF_ENDOFSTREAM.0) as u32, 0);
                let Some(sample) = sample else { continue };
                let buffer = sample.ConvertToContiguousBuffer().unwrap();
                let (mut data, mut len) = (std::ptr::null_mut(), 0);
                buffer.Lock(&mut data, None, Some(&mut len)).unwrap();
                let picture = std::slice::from_raw_parts(data, len as usize).to_vec();
                buffer.Unlock().unwrap();
                return picture;
            }
        }
    }

    /// Reads until a picture is `wanted`, which fails after five seconds.
    fn read_until(&self, wanted: impl Fn(&[u8]) -> bool) {
        let deadline = Instant::now() + Duration::from_secs(5);
        while !wanted(&self.read()) {
            assert!(Instant::now() < deadline, "the picture never came");
        }
    }
}

impl Drop for Viewer {
    fn drop(&mut self) {
        unsafe { self.activate.ShutdownObject().unwrap() };
    }
}

/// HeadStart's end, serving on a thread.
struct Sender {
    tap: Arc<Tap>,
    stop: Arc<headstart_camera::windows::Stop>,
    name: String,
    thread: Option<JoinHandle<()>>,
}

impl Sender {
    fn start(shape: Shape) -> Sender {
        Sender::serve(Server::new(shape, FOR_ANYONE).unwrap())
    }

    fn serve(server: Server) -> Sender {
        let tap = Arc::new(Tap::default());
        let (stop, name, its_tap) = (server.stop(), server.name.clone(), tap.clone());
        let thread = std::thread::spawn(move || server.serve(&its_tap, |_| {}).unwrap());
        Sender { tap, stop, name, thread: Some(thread) }
    }

    fn offer(&self, picture: &[u8]) {
        self.tap
            .offer(|b| {
                b.clear();
                b.extend_from_slice(picture);
                Ok::<(), std::convert::Infallible>(())
            })
            .unwrap();
    }

    fn wait_for_viewer(&self) {
        let deadline = Instant::now() + Duration::from_secs(5);
        while !self.tap.wanted() {
            assert!(Instant::now() < deadline, "no viewer came");
            std::thread::sleep(Duration::from_millis(5));
        }
    }
}

impl Drop for Sender {
    fn drop(&mut self) {
        self.stop.set();
        self.thread.take().unwrap().join().unwrap();
    }
}

fn picture(n: u8) -> Vec<u8> {
    (0..shape().frame_len()).map(|i| (i as u8).wrapping_mul(7).wrapping_add(n)).collect()
}

#[test]
fn every_byte_of_a_picture_reaches_the_viewer() {
    media_foundation();
    let sender = Sender::start(shape());
    let viewer = Viewer::of(&sender.name);
    assert_eq!(viewer.read(), shape().black(), "a viewer there before the first frame sees black");
    sender.wait_for_viewer();
    for n in 1..20 {
        sender.offer(&picture(n));
        viewer.read_until(|p| p == picture(n));
    }
}

#[test]
fn a_viewer_with_no_headstart_behind_its_camera_still_gets_pictures() {
    media_foundation();
    let viewer = Viewer::of(&wire::pipe_name([0x11; 16]));
    for _ in 0..3 {
        assert_eq!(viewer.read(), shape().black());
    }
}

#[test]
fn headstart_going_leaves_the_last_picture_and_coming_back_goes_on() {
    media_foundation();
    let sender = Sender::start(shape());
    let viewer = Viewer::of(&sender.name);
    viewer.read();
    sender.wait_for_viewer();
    sender.offer(&picture(9));
    viewer.read_until(|p| p == picture(9));
    drop(sender);
    for _ in 0..3 {
        assert_eq!(viewer.read(), picture(9));
    }
}

#[test]
fn the_viewer_leaving_lets_the_capture_stop_copying_and_another_may_come() {
    media_foundation();
    let sender = Sender::start(shape());
    for n in 1..4 {
        let viewer = Viewer::of(&sender.name);
        viewer.read();
        sender.wait_for_viewer();
        sender.offer(&picture(n));
        viewer.read_until(|p| p == picture(n));
        drop(viewer);
        let deadline = Instant::now() + Duration::from_secs(5);
        while sender.tap.wanted() {
            assert!(Instant::now() < deadline, "frames are still copied for a viewer that left");
            sender.offer(&picture(0));
            std::thread::sleep(Duration::from_millis(5));
        }
    }
}

/// Asks `stream` for a picture, as the camera service does, and waits for it.
fn request(stream: &IMFMediaStream2) -> Vec<u8> {
    unsafe {
        stream.RequestSample(None).unwrap();
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let Ok(event) = stream.GetEvent(MF_EVENT_FLAG_NO_WAIT) else {
                assert!(Instant::now() < deadline, "no picture came");
                std::thread::sleep(Duration::from_millis(5));
                continue;
            };
            if event.GetType().unwrap() != MEMediaSample.0 as u32 {
                continue;
            }
            let sample: IMFSample = IUnknown::try_from(&event.GetValue().unwrap()).unwrap().cast().unwrap();
            let buffer = sample.ConvertToContiguousBuffer().unwrap();
            let (mut data, mut len) = (std::ptr::null_mut(), 0);
            buffer.Lock(&mut data, None, Some(&mut len)).unwrap();
            let picture = std::slice::from_raw_parts(data, len as usize).to_vec();
            buffer.Unlock().unwrap();
            return picture;
        }
    }
}

fn wait_for_no_viewer(sender: &Sender) {
    let deadline = Instant::now() + Duration::from_secs(5);
    while sender.tap.wanted() {
        assert!(Instant::now() < deadline, "frames are still copied for a viewer that left");
        sender.offer(&picture(0));
        std::thread::sleep(Duration::from_millis(5));
    }
}

/// The camera service keeps one source for every viewer, and stops and starts its stream as they
/// come and go or change its size or rate. OpenTrack had a black picture from its first moment, and
/// every app after the first one had.
#[test]
fn a_stream_stopped_through_its_state_lets_the_capture_rest_and_starts_again() {
    media_foundation();
    let sender = Sender::start(shape());
    let source: IMFMediaSourceEx = unsafe { activator(&sender.name, shape()).ActivateObject().unwrap() };
    let start = || unsafe { source.Start(&source.CreatePresentationDescriptor().unwrap(), &GUID::zeroed(), &Default::default()) };
    start().unwrap();
    let stream: IMFMediaStream2 = unsafe {
        let event = source.GetEvent(MEDIA_EVENT_GENERATOR_GET_EVENT_FLAGS(0)).unwrap();
        assert_eq!(event.GetType().unwrap(), MENewStream.0 as u32);
        IUnknown::try_from(&event.GetValue().unwrap()).unwrap().cast().unwrap()
    };
    // (Both ways on again, and both one after the other.)
    let ways: [&dyn Fn(); 4] = [
        &|| start().unwrap(),
        &|| unsafe { stream.SetStreamState(MF_STREAM_STATE_RUNNING).unwrap() },
        &|| {
            start().unwrap();
            unsafe { stream.SetStreamState(MF_STREAM_STATE_RUNNING).unwrap() }
        },
        &|| {
            unsafe { stream.SetStreamState(MF_STREAM_STATE_RUNNING).unwrap() };
            start().unwrap()
        },
    ];
    let shows = |n| {
        sender.wait_for_viewer();
        sender.offer(&picture(n));
        let deadline = Instant::now() + Duration::from_secs(5);
        while request(&stream) != picture(n) {
            assert!(Instant::now() < deadline, "the picture never came");
        }
    };
    shows(0);
    for (n, on) in (1..).zip(ways) {
        unsafe {
            stream.SetStreamState(MF_STREAM_STATE_STOPPED).unwrap();
            assert_eq!(stream.GetStreamState().unwrap(), MF_STREAM_STATE_STOPPED);
            assert_eq!(stream.RequestSample(None).unwrap_err().code(), MF_E_INVALIDREQUEST);
        }
        wait_for_no_viewer(&sender);
        on();
        assert_eq!(unsafe { stream.GetStreamState().unwrap() }, MF_STREAM_STATE_RUNNING);
        shows(n);
    }
    unsafe {
        stream.SetStreamState(MF_STREAM_STATE_PAUSED).unwrap();
        assert_eq!(stream.RequestSample(None).unwrap_err().code(), MF_E_INVALIDREQUEST);
        start().unwrap();
        request(&stream);
        source.Shutdown().unwrap();
        assert_eq!(stream.SetStreamState(MF_STREAM_STATE_RUNNING).unwrap_err().code(), MF_E_SHUTDOWN);
    }
    wait_for_no_viewer(&sender);
}

#[test]
fn a_viewer_that_leaves_before_headstart_sees_it_does_not_end_the_sharing() {
    media_foundation();
    let server = Server::new(shape(), FOR_ANYONE).unwrap();
    drop(std::fs::File::open(&server.name).unwrap());
    let sender = Sender::serve(server);
    let viewer = Viewer::of(&sender.name);
    viewer.read();
    sender.wait_for_viewer();
    sender.offer(&picture(1));
    viewer.read_until(|p| p == picture(1));
}

#[test]
fn a_pipe_or_shape_headstart_would_not_ask_for_makes_no_source() {
    media_foundation();
    let good = wire::pipe_name([0x22; 16]);
    let makes = |activate: IMFActivate| unsafe { activate.ActivateObject::<IMFMediaSource>() }.is_ok();
    assert!(makes(activator(&good, shape())));
    for name in ["", r"\\.\pipe\lsass", r"\\elsewhere\pipe\HeadstartCamera.1.22222222222222222222222222222222", r"C:\Windows\win.ini", &format!("{good}22")] {
        assert!(!makes(activator(name, shape())), "{name}");
    }
    for size in [(0, 48), (64, 0), (63, 48), (u32::MAX, u32::MAX), (8192, 8192)] {
        let mut wrong = shape();
        (wrong.width, wrong.height) = size;
        assert!(!makes(activator(&good, wrong)), "{size:?}");
    }
    for fps in [(30, 0), (0, 0), (1000, 1)] {
        let mut wrong = shape();
        wrong.fps = fps;
        assert!(!makes(activator(&good, wrong)), "{fps:?}");
    }
}

/// Sends `messages` one after another, each to a reader of its own, and then goes.
fn hostile(name: String, messages: Vec<Vec<u8>>) -> JoinHandle<()> {
    struct Pipe(HANDLE);
    unsafe impl Send for Pipe {}
    let pipe = unsafe { CreateNamedPipeW(&HSTRING::from(name.as_str()), PIPE_ACCESS_OUTBOUND, PIPE_TYPE_BYTE, 1, 1 << 16, 0, 0, None) };
    assert!(!pipe.is_invalid());
    let pipe = Pipe(pipe);
    std::thread::spawn(move || {
        let pipe = pipe;
        for message in messages {
            unsafe {
                let _ = ConnectNamedPipe(pipe.0, None);
                // A reader that hangs up on it ends the write.
                let _ = WriteFile(pipe.0, Some(&message), None, None);
                std::thread::sleep(Duration::from_millis(50));
                let _ = DisconnectNamedPipe(pipe.0);
            }
        }
        unsafe { CloseHandle(pipe.0).unwrap() };
    })
}

#[test]
fn nothing_but_a_whole_frame_of_the_camera_s_own_shape_is_ever_shown() {
    media_foundation();
    let good = wire::header(&shape());
    let body = vec![200u8; shape().frame_len()];
    let field = |at: usize, v: u32| {
        let mut h = good;
        h[at..at + 4].copy_from_slice(&v.to_le_bytes());
        [&h[..], &body].concat()
    };
    let other = wire::header(&Shape::new(4096, 4096, (30, 1)).unwrap());
    let messages = vec![
        b"GET / HTTP/1.1\r\n\r\n".repeat(400),
        vec![0xff; 8000],
        field(0, 0),
        field(4, 99),
        field(8, 4096),
        field(12, u32::MAX),
        field(16, 0),
        field(16, u32::MAX),
        [&other[..], &body].concat(),
        good[..7].to_vec(),
        good.to_vec(),
        [&good[..], &body[..body.len() - 1]].concat(),
    ];
    assert_eq!(good.len(), HEADER_LEN);
    let name = wire::pipe_name([0x33; 16]);
    let sent = hostile(name.clone(), messages);
    let viewer = Viewer::of(&name);
    while !sent.is_finished() {
        assert_eq!(viewer.read(), shape().black());
    }
    sent.join().unwrap();
    assert_eq!(viewer.read(), shape().black());
}

#[test]
fn the_objects_answer_for_the_interfaces_under_theirs() {
    media_foundation();
    unsafe {
        let activate = activator(&wire::pipe_name([0x44; 16]), shape());
        activate.cast::<IMFAttributes>().unwrap();
        let source: IUnknown = activate.ActivateObject::<IMFMediaSourceEx>().unwrap().cast().unwrap();
        source.cast::<IMFMediaSource>().unwrap();
        source.cast::<IMFMediaEventGenerator>().unwrap();
        source.cast::<IMFGetService>().unwrap();
        source.cast::<IKsControl>().unwrap();
        let source: IMFMediaSourceEx = source.cast().unwrap();
        let attributes = source.GetStreamAttributes(0).unwrap();
        assert_eq!(attributes.GetUINT32(&MF_DEVICESTREAM_FRAMESERVER_SHARED).unwrap(), 1);
        assert!(source.GetStreamAttributes(1).is_err());
        assert_eq!(source.GetSourceAttributes().unwrap(), source.GetSourceAttributes().unwrap(), "a reference, not a copy");
        source.Shutdown().unwrap();
        assert_eq!(source.CreatePresentationDescriptor().unwrap_err().code(), MF_E_SHUTDOWN);
        let mut raw = std::ptr::null_mut();
        assert!(DllGetClassObject(&GUID::zeroed(), &IClassFactory::IID, &mut raw).is_err());
    }
}

/// In a process of its own: other tests' objects keep the DLL loaded too.
#[test]
fn the_dll_may_go_once_its_last_viewer_has() {
    let test = std::process::Command::new(std::env::current_exe().unwrap()).args(["--ignored", "--exact", "the_dll_may_go"]).output().unwrap();
    assert!(test.status.success() && String::from_utf8_lossy(&test.stdout).contains("1 passed"), "{test:?}");
}

#[test]
#[ignore = "run by the test above"]
fn the_dll_may_go() {
    media_foundation();
    assert_eq!(DllCanUnloadNow(), S_OK);
    let sender = Sender::start(shape());
    for _ in 0..20 {
        let viewer = Viewer::of(&sender.name);
        viewer.read();
        assert_eq!(DllCanUnloadNow(), S_FALSE);
        drop(viewer);
        let deadline = Instant::now() + Duration::from_secs(5);
        while DllCanUnloadNow() != S_OK {
            assert!(Instant::now() < deadline, "an object was never let go");
            std::thread::sleep(Duration::from_millis(5));
        }
    }
}
