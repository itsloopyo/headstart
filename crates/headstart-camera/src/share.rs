// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera as a session uses it: switched on with the shape of the session's frames, and off
//! again, on a thread of its own, so nothing the system does about it holds the tracking up.

use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use crate::tap::Tap;
use crate::wire::Shape;

#[cfg(target_os = "linux")]
use crate::linux as system;
#[cfg(windows)]
use crate::windows as system;

pub use system::Frame;

/// Why other apps cannot have the camera.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum Why {
    #[error("this Windows has no virtual cameras: they came with Windows 11")]
    OldWindows,
    #[error("the camera is not set up on this computer")]
    NotSetUp,
    /// The version that is loaded.
    #[error("v4l2loopback {0} is too old to use safely")]
    OldModule(String),
    #[error("another program is sending pictures to HeadStart Camera")]
    InUse,
    #[error("the system does not let HeadStart make a camera: {0}")]
    Denied(String),
    #[error("{0}")]
    Other(String),
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub enum State {
    #[default]
    Off,
    Starting,
    /// Other apps can pick it, and none is showing it.
    Ready,
    Viewing,
    Failed(Why),
}

pub type Log = Arc<dyn Fn(&str) + Send + Sync>;

/// What the publishing thread tells the rest by.
#[derive(Clone)]
pub struct Report {
    state: Arc<Mutex<State>>,
    log: Log,
}

impl Report {
    pub fn is(&self, state: State) {
        match &state {
            State::Failed(why) => self.say(&format!("sharing the camera failed: {why}")),
            State::Viewing => self.say("another app is showing HeadStart Camera"),
            State::Ready => self.say("HeadStart Camera is ready, with no app showing it"),
            State::Off | State::Starting => {}
        }
        *self.state.lock().expect("the shared camera's state") = state;
    }

    pub fn say(&self, line: &str) {
        (self.log)(line);
    }
}

struct Running {
    stop: system::Stopper,
    thread: JoinHandle<()>,
}

/// How long a session that ends waits for its camera to go.
const GOING: Duration = Duration::from_secs(5);

pub struct Share {
    tap: Arc<Tap<Frame>>,
    report: Report,
    running: Option<Running>,
    /// Threads told to stop, which end by themselves.
    stopping: Vec<JoinHandle<()>>,
}

impl Share {
    pub fn new(log: Log) -> Share {
        Share { tap: Arc::default(), report: Report { state: Arc::default(), log }, running: None, stopping: Vec::new() }
    }

    /// Where the capture leaves its frames.
    pub fn tap(&self) -> Arc<Tap<Frame>> {
        self.tap.clone()
    }

    pub fn state(&self) -> State {
        self.report.state.lock().expect("the shared camera's state").clone()
    }

    /// Lists the camera, with pictures of `width` x `height` at `fps`. It returns at once, and
    /// [`state`](Share::state) says how it went.
    pub fn start(&mut self, width: u32, height: u32, fps: f64) {
        self.stop();
        self.report.is(State::Starting);
        let shape = match Shape::new(width, height, ((fps * 1000.0).round() as u32, 1000)) {
            Ok(shape) => shape,
            Err(e) => return self.report.is(State::Failed(Why::Other(format!("other apps cannot be given {e}")))),
        };
        let stop = system::Stopper::default();
        // The last one's camera goes before this one's comes: they have one name.
        let before = std::mem::take(&mut self.stopping);
        let (tap, report, stopped) = (self.tap.clone(), self.report.clone(), stop.clone());
        let thread = std::thread::Builder::new()
            .name("shared-camera".into())
            .spawn(move || {
                before.into_iter().for_each(|t| t.join().expect("the shared camera's thread panicked"));
                if let Err(why) = system::publish(shape, &tap, &stopped, &report) {
                    report.is(State::Failed(why));
                }
                tap.set_wanted(false);
            })
            .expect("spawning the shared camera's thread");
        self.running = Some(Running { stop, thread });
    }

    /// Takes the camera off the list, without waiting for it to go.
    pub fn stop(&mut self) {
        if let Some(running) = self.running.take() {
            running.stop.stop();
            self.stopping.push(running.thread);
            // (Last, so that a thread on its way out does not say it is ready.)
            self.report = Report { state: Arc::default(), log: self.report.log.clone() };
        }
        self.report.is(State::Off);
    }
}

impl Drop for Share {
    /// Waits for the camera to be gone: it goes with the session that fed it.
    fn drop(&mut self) {
        self.stop();
        let deadline = Instant::now() + GOING;
        for thread in self.stopping.drain(..) {
            while !thread.is_finished() {
                if Instant::now() > deadline {
                    // The system has the thread: the webcam's stop must not hang with it.
                    return self.report.say(&format!("HeadStart Camera was not gone after {} seconds", GOING.as_secs()));
                }
                std::thread::sleep(Duration::from_millis(5));
            }
            thread.join().expect("the shared camera's thread panicked");
        }
    }
}
