// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a webcam's exposure comes to in the room it is in, and that the camera is left as it was
//! found:
//!
//!     HEADSTART_LIVE_CAMERA=<part of its name> cargo test -p headstart-webcam --test live_exposure -- --ignored --nocapture

#![cfg(target_os = "linux")]

use std::sync::Arc;
use std::time::{Duration, Instant};

use headstart_camera::tap::Tap;
use headstart_webcam::camera::{list, Camera};
use headstart_webcam::exposure::centre_look;
use headstart_webcam::log::Log;

#[test]
#[ignore = "needs a webcam: set HEADSTART_LIVE_CAMERA"]
fn a_webcam_s_picture_is_lit() {
    let wanted = std::env::var("HEADSTART_LIVE_CAMERA").expect("HEADSTART_LIVE_CAMERA is part of the camera's name");
    let found = list().unwrap().into_iter().find(|c| c.name.contains(&wanted)).expect("a camera of that name");
    let dir = tempfile::tempdir().unwrap();
    let log = Log::open(&dir.path().join("webcam.log")).unwrap();
    let mut camera = Camera::open(&found.id, dir.path(), &log, Arc::new(Tap::default())).unwrap();
    let (w, h) = (camera.format.width as usize, camera.format.height as usize);
    let (start, mut said, mut luma, mut frames) = (Instant::now(), Instant::now(), Vec::new(), 0);
    while start.elapsed() < Duration::from_secs(25) {
        if camera.read(&mut luma, Duration::from_secs(1)).unwrap().is_none() {
            continue;
        }
        frames += 1;
        camera.after_frame(&luma, false).unwrap();
        if said.elapsed() >= Duration::from_secs(1) {
            let look = centre_look(&luma, w, h);
            println!("{:4.1} s: mean {:3.0}, spread {:3.0}, {frames} frames, {:?}", start.elapsed().as_secs_f64(), look.mean, look.spread, camera.exposure);
            (said, frames) = (Instant::now(), 0);
        }
    }
    let mean = centre_look(&luma, w, h).mean;
    camera.close().unwrap();
    println!("{}", std::fs::read_to_string(dir.path().join("webcam.log")).unwrap());
    assert!(std::fs::read_dir(dir.path()).unwrap().all(|f| f.unwrap().path().extension().is_some_and(|e| e == "log")), "a settings record was left");
    assert!(mean >= 40.0, "the picture is dark: a mean of {mean:.0}");
}
