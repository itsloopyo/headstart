// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! headshot-runtime's session on frames a test gives it, as Headstart's session runs it, for the
//! tests that open a webcam themselves.

use std::path::PathBuf;
use std::sync::mpsc::{self, Sender};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use headshot::tracker::{PoseReads, Status};
use headshot_host::camera::{CameraInfo, Opened};
use headshot_host::{Backend, Config, FrameReport, Out, Ready, Session};
use headshot_ort::Files;

#[derive(Default)]
pub struct Seen {
    pub status: Status,
    /// Capture to the runtime's report, for each pose since these were last taken.
    pub pose_ms: Vec<f64>,
}

pub struct Tracking {
    pub session: Session,
    pub seen: Arc<Mutex<Seen>>,
    thread: JoinHandle<Result<(), String>>,
}

impl Tracking {
    /// Returns once the models have loaded.
    pub fn start(fov_deg: f64) -> Tracking {
        let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        let files = Files {
            onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }),
            models: crate_dir.join("../../headshot-runtime/models"),
        };
        let config = Config { files, coreml: PathBuf::new(), backend: Backend::OnnxRuntime, priority: true, fov_deg: Some(fov_deg), pose_reads: PoseReads::default(), camera_tilt: false };
        let (session, inbox) = headshot_host::session();
        let seen = Arc::new(Mutex::new(Seen::default()));
        let (ready, loaded) = mpsc::channel();
        let mut out = Report { seen: seen.clone(), ready };
        let thread = std::thread::spawn(move || headshot_host::run(&config, inbox, &mut out));
        loaded.recv().expect("the tracker ended before it was ready");
        Tracking { session, seen, thread }
    }

    pub fn stop(self) {
        self.session.stop();
        self.thread.join().unwrap().unwrap();
    }
}

struct Report {
    seen: Arc<Mutex<Seen>>,
    ready: Sender<()>,
}

impl Out for Report {
    fn frame(&mut self, frame: &FrameReport) {
        let mut seen = self.seen.lock().unwrap();
        seen.status = frame.status.clone();
        if let Some(pose) = &frame.published.pose {
            seen.pose_ms.push((frame.now_ns - pose.capture_ns) as f64 / 1e6);
        }
    }

    fn error(&mut self, why: String) {
        panic!("{why}");
    }

    fn ready(&mut self, _ready: &Ready) {
        self.ready.send(()).unwrap();
    }

    fn cameras(&mut self, _cameras: Result<Vec<CameraInfo>, String>) {}
    fn started(&mut self, _opened: &Opened) {}
    fn start_failed(&mut self, _why: String) {}
    fn centre_set(&mut self) {}
    fn centre_refused(&mut self, _why: String) {}
    fn ended(&mut self, _why: String) {}
}
