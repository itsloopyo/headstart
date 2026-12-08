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
    jobs: Sender<Grey>,
    answers: Receiver<Result<CameraTilt, String>>,
    schedule: Schedule,
}

impl TiltWatch {
    /// Starts the thread, which loads the net there so the session does not wait on it.
    pub fn start(files: Files) -> Result<TiltWatch, String> {
        let (jobs, jobs_rx) = mpsc::channel::<Grey>();
        let (answers_tx, answers) = mpsc::channel();
        std::thread::Builder::new()
            .name("webcam-tilt".into())
            .spawn(move || measure_each(&files, jobs_rx, &answers_tx))
            .map_err(|e| format!("starting the camera tilt thread: {e}"))?;
        Ok(TiltWatch { jobs, answers, schedule: Schedule::default() })
    }

    /// Takes the thread's answer, if one came, and sends it this `width` x `height` frame when
    /// the schedule says to. Returns the tilt once it is measured, or why it will not be; the
    /// watch is done with either.
    pub fn frame(&mut self, luma: &[u8], width: usize, height: usize, now_ns: i64) -> Option<Result<CameraTilt, String>> {
        match self.answers.try_recv() {
            Ok(Ok(read)) => {
                if let Some(tilt) = self.schedule.answered(read) {
                    return Some(Ok(tilt));
                }
            }
            Ok(Err(why)) => return Some(Err(why)),
            Err(TryRecvError::Empty) => {}
            Err(TryRecvError::Disconnected) => return Some(Err("the camera tilt thread ended".into())),
        }
        if self.schedule.send_now(now_ns) && self.jobs.send(Grey { luma: luma.to_vec(), width, height }).is_err() {
            // The thread ends with its error as its answer, which may be waiting.
            return Some(Err(match self.answers.try_recv() {
                Ok(Err(why)) => why,
                _ => "the camera tilt thread ended".into(),
            }));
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

    fn shipped() -> Files {
        let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        Files { onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }), models: crate_dir.join("../../headshot-runtime/models") }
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
