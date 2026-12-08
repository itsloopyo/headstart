// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! headshot's tracker in the replay harness's lockstep, for the tests that run recordings.

use std::collections::VecDeque;
use std::path::PathBuf;

use headshot::pose::Pose;
use headshot::tracker::{Frame, Lane, LaneJob, Tracker};
use headshot_ort::{block_on, now_ns, Files, FrameNets, LaneNets};

/// The ONNX Runtime `pixi run fetch-onnxruntime` keeps and the models the app ships.
pub fn files() -> Files {
    let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    Files { onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }), models: crate_dir.join("../../headshot-runtime/models") }
}

/// Every frame is read, the clock is the frames' capture times from 0, and each lane job runs
/// after the frame that made it, its answer applied `delay` frames read later (0: before the
/// next frame).
pub struct Lockstep {
    pub tracker: Tracker<FrameNets>,
    lane: Lane<LaneNets>,
    delay: u64,
    deferred: VecDeque<(u64, LaneJob)>,
    read: u64,
}

impl Lockstep {
    pub fn new(files: &Files, fov_deg: f64, delay: u64) -> Lockstep {
        let mut tracker = Tracker::new(FrameNets::load(files).unwrap(), now_ns, fov_deg);
        // The harness's clock reads 0 when its tracker starts.
        tracker.replay_from(0);
        Lockstep { tracker, lane: Lane::new(LaneNets::load(files).unwrap(), now_ns), delay, deferred: VecDeque::new(), read: 0 }
    }

    /// The pose this frame published, if it published one.
    pub fn process(&mut self, frame: &Frame) -> Option<Pose> {
        if !self.tracker.admit(frame).unwrap() {
            return None;
        }
        if let Some(job) = self.tracker.take_lane_job() {
            self.deferred.push_back((self.read + self.delay, job));
        }
        let published = block_on(self.tracker.track()).unwrap();
        while self.deferred.front().is_some_and(|(due, _)| *due <= self.read) {
            let (_, job) = self.deferred.pop_front().expect("checked above");
            self.tracker.lane_answer(block_on(self.lane.run(job)));
        }
        self.read += 1;
        published
    }
}
