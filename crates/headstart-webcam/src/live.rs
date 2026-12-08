// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! headshot's tracker on live frames: the localizer lane on a thread of its own beside the
//! frame loop, its answer applied on the first frame after it lands, and every thread the
//! nets start raised ([`crate::priority`]).

use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};
use std::thread::JoinHandle;

use headshot::nets;
use headshot::pose::Pose;
use headshot::tracker::{Frame, Lane, LaneAnswer, LaneJob, Tracker};
use headshot_ort::{block_on, now_ns, Files, FrameNets, LaneNets, LoadError};

pub struct LiveTracker {
    pub tracker: Tracker<FrameNets>,
    lane: LaneThread,
}

impl LiveTracker {
    pub fn new(files: &Files, fov_deg: f64) -> Result<LiveTracker, LoadError> {
        let lane = LaneThread::start(Lane::new(LaneNets::load(files)?, now_ns));
        let nets = FrameNets::load_with_thread_start(files, crate::priority::raise_current_thread)?;
        Ok(LiveTracker { tracker: Tracker::new(nets, now_ns, fov_deg), lane })
    }

    /// Reads one camera frame. Returns the pose when this frame published one; None when the
    /// frame was shed by the pacing, or no head is tracked. A net's failure on either thread
    /// is returned as an error.
    pub fn process(&mut self, frame: &Frame) -> Result<Option<Pose>, nets::Error> {
        if let Some(answer) = self.lane.answered() {
            self.tracker.lane_answer(answer);
        }
        if !self.tracker.admit(frame)? {
            return Ok(None);
        }
        if let Some(job) = self.tracker.take_lane_job() {
            self.lane.send(job);
        }
        block_on(self.tracker.track())
    }
}

/// The lane's thread. The tracker makes no job while one is out, so at most one answer waits.
struct LaneThread {
    jobs: Option<Sender<LaneJob>>,
    answers: Receiver<Result<LaneAnswer, nets::Error>>,
    thread: Option<JoinHandle<()>>,
}

impl LaneThread {
    fn start(mut lane: Lane<LaneNets>) -> LaneThread {
        let (jobs, rx) = mpsc::channel::<LaneJob>();
        let (tx, answers) = mpsc::channel();
        let thread = std::thread::Builder::new()
            .name("webcam-localizer".into())
            .spawn(move || {
                crate::priority::raise_current_thread();
                for job in rx {
                    tx.send(block_on(lane.run(job))).expect("the lane thread's owner keeps the answers until it has joined the thread");
                }
            })
            .expect("spawning the localizer thread");
        LaneThread { jobs: Some(jobs), answers, thread: Some(thread) }
    }

    fn send(&mut self, job: LaneJob) {
        if self.jobs.as_ref().expect("the lane runs while the tracker lives").send(job).is_err() {
            self.rethrow();
        }
    }

    fn answered(&mut self) -> Option<Result<LaneAnswer, nets::Error>> {
        match self.answers.try_recv() {
            Ok(answer) => Some(answer),
            Err(TryRecvError::Empty) => None,
            Err(TryRecvError::Disconnected) => self.rethrow(),
        }
    }

    /// The lane hangs up only by panicking; its panic goes on in the frame loop's thread.
    fn rethrow(&mut self) -> ! {
        let thread = self.thread.take().expect("the lane's thread is joined once");
        std::panic::resume_unwind(thread.join().expect_err("the localizer thread stopped without panicking"))
    }
}

impl Drop for LaneThread {
    fn drop(&mut self) {
        drop(self.jobs.take());
        if let Some(t) = self.thread.take() {
            t.join().expect("the localizer thread panicked");
        }
    }
}
