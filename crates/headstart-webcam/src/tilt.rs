// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera's tilt, measured by headshot's camera tilt net on a thread of its own while the
//! session tracks. [`Schedule`] says which frames go to it; once it has the tilt, the thread
//! ends and its net goes with it.

use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};

use headshot::camera_tilt::{self, CameraTilt, Schedule};
use headshot_ort::{block_on, Files, TiltSession};

struct Grey {
    luma: Vec<u8>,
    width: usize,
    height: usize,
}

pub struct TiltWatch {
    files: Files,
    jobs: Sender<Grey>,
    answers: Receiver<Result<CameraTilt, String>>,
    schedule: Schedule,
    /// The thread has a frame it has not answered.
    waiting: bool,
    /// The frame the thread has was sent before a restart, so its answer is let go.
    stale: bool,
}

impl TiltWatch {
    /// Starts the thread, which loads the net there so the session does not wait on it.
    pub fn start(files: Files) -> Result<TiltWatch, String> {
        let (jobs, jobs_rx) = mpsc::channel::<Grey>();
        let (answers_tx, answers) = mpsc::channel();
        std::thread::Builder::new()
            .name("webcam-tilt".into())
            .spawn({
                let files = files.clone();
                move || measure_each(&files, jobs_rx, &answers_tx)
            })
            .map_err(|e| format!("starting the camera tilt thread: {e}"))?;
        Ok(TiltWatch { files, jobs, answers, schedule: Schedule::default(), waiting: false, stale: false })
    }

    /// Measures from the start, on frames from now on. The thread and its net go on, unless the
    /// frame it has now fails.
    pub fn restart(&mut self) {
        self.stale |= self.waiting;
        self.schedule = Schedule::default();
    }

    /// Takes the thread's answer, if one came, and sends it this `width` x `height` frame when
    /// the schedule says to. Returns the tilt once it is measured, or why it will not be; the
    /// watch is done with either.
    pub fn frame(&mut self, luma: &[u8], width: usize, height: usize, now_ns: i64) -> Option<Result<CameraTilt, String>> {
        match self.answers.try_recv() {
            Ok(Ok(read)) => {
                self.waiting = false;
                if std::mem::take(&mut self.stale) {
                    // Read before the restart.
                } else if let Some(tilt) = self.schedule.answered(read) {
                    return Some(Ok(tilt));
                }
            }
            Ok(Err(_)) if self.stale => {
                // The camera may have been moving then. The thread ended with the error, so a new one measures.
                match TiltWatch::start(self.files.clone()) {
                    Ok(watch) => *self = watch,
                    Err(why) => return Some(Err(why)),
                }
            }
            Ok(Err(why)) => return Some(Err(why)),
            Err(TryRecvError::Empty) => {}
            Err(TryRecvError::Disconnected) => return Some(Err("the camera tilt thread ended".into())),
        }
        if !self.waiting && self.schedule.send_now(now_ns) {
            if self.jobs.send(Grey { luma: luma.to_vec(), width, height }).is_err() {
                // The thread ends with its error as its answer, which may be waiting.
                return Some(Err(match self.answers.try_recv() {
                    Ok(Err(why)) => why,
                    _ => "the camera tilt thread ended".into(),
                }));
            }
            self.waiting = true;
        }
        None
    }
}

/// Loads the net, then measures each frame it is sent. Ends with its first error, as the answer.
fn measure_each(files: &Files, jobs: Receiver<Grey>, answers: &Sender<Result<CameraTilt, String>>) {
    crate::priority::lower_current_thread();
    // One thread: ONNX Runtime then runs on this one and starts none of its own.
    let mut net = match TiltSession::load(files, 1) {
        Ok(net) => net,
        Err(e) => return drop(answers.send(Err(e.to_string()))),
    };
    for grey in jobs {
        let read = block_on(camera_tilt::measure(&mut net, &grey.luma, grey.width, grey.height)).map_err(|e| e.to_string());
        let failed = read.is_err();
        if answers.send(read).is_err() || failed {
            break;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use std::time::{Duration, Instant};

    use headshot::camera_tilt::TILT_EVERY_NS;

    #[test]
    fn restarted_it_measures_on_frames_from_then_on_and_lets_go_of_the_answer_still_to_come() {
        let (jobs, sent) = mpsc::channel();
        let (answer, answers) = mpsc::channel();
        let mut watch = TiltWatch { files: shipped(), jobs, answers, schedule: Schedule::default(), waiting: false, stale: false };
        let read = |pitch_deg: f64| {
            let p = pitch_deg.to_radians();
            Ok(CameraTilt { up: [0.0, -p.cos(), p.sin()], roll_deg: 0.0, pitch_deg, fov_deg: 75.0, roll_sd_deg: 1.0, pitch_sd_deg: 1.0, log_focal_sd: 0.1 })
        };
        let frame = |watch: &mut TiltWatch, second: i64| watch.frame(&[0; 4], 2, 2, second * TILT_EVERY_NS);
        assert!(frame(&mut watch, 0).is_none());
        answer.send(read(-20.0)).unwrap();
        assert!(frame(&mut watch, 1).is_none());
        assert_eq!(sent.try_iter().count(), 2);
        watch.restart();
        watch.restart();
        assert!(frame(&mut watch, 2).is_none());
        assert_eq!(sent.try_iter().count(), 0, "one frame at a time goes to the thread");
        answer.send(read(-20.0)).unwrap();
        for second in 3..6 {
            assert!(frame(&mut watch, second).is_none(), "second {second}");
            assert_eq!(sent.try_iter().count(), 1);
            answer.send(read(10.0)).unwrap();
        }
        let tilt = frame(&mut watch, 6).expect("three reads since the restart").unwrap();
        assert!((tilt.pitch_deg - 10.0).abs() < 1e-9, "{tilt:?}");
    }

    fn shipped() -> Files {
        let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        Files { onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }), models: crate_dir.join("../../headshot-runtime/models") }
    }

    #[test]
    fn a_frame_from_before_a_restart_that_fails_does_not_end_the_measuring() {
        let (jobs, _sent) = mpsc::channel();
        let (answer, answers) = mpsc::channel();
        let mut watch = TiltWatch { files: shipped(), jobs, answers, schedule: Schedule::default(), waiting: false, stale: false };
        let luma = vec![128u8; 640 * 480];
        assert!(watch.frame(&luma, 640, 480, 0).is_none());
        watch.restart();
        answer.send(Err("the fit did not settle".into())).unwrap();
        assert!(watch.frame(&luma, 640, 480, 1).is_none());
        assert!(watch.waiting && !watch.stale, "a frame since is with a new thread");
    }

    #[test]
    fn the_shipped_tilt_net_loads_on_one_thread() {
        TiltSession::load(&shipped(), 1).unwrap();
    }

    #[test]
    fn a_net_that_will_not_load_is_answered_as_why_not() {
        let models = tempfile::tempdir().unwrap();
        let mut watch = TiltWatch::start(Files { models: models.path().to_path_buf(), ..shipped() }).unwrap();
        let luma = vec![128u8; 640 * 480];
        let started = Instant::now();
        let why = loop {
            if let Some(answer) = watch.frame(&luma, 640, 480, headshot_ort::now_ns()) {
                break answer.expect_err("there is no net to measure with");
            }
            assert!(started.elapsed() < Duration::from_secs(10), "no answer from the tilt thread");
            std::thread::sleep(Duration::from_millis(10));
        };
        assert!(why.contains("geocalib"), "{why}");
    }
}
