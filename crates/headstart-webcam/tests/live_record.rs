// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Records a webcam to an .hcr clip while the tracker runs on it as Headstart's session does
//! (the camera's exposure and focus included), printing each time tracking is gained or
//! lost. The clip replays through the `replay` test.
//!
//!     HEADSTART_LIVE_CAMERA=<symbolic link> HEADSTART_LIVE_OUT=<clip.hcr>
//!     HEADSTART_LIVE_SECONDS=<seconds, default 60> HEADSTART_LIVE_FOV=<diagonal degrees, default 56>
//!     cargo test -p headstart-webcam --release --test live_record -- --ignored --nocapture

use std::fs::File;
use std::io::{BufWriter, Seek, SeekFrom, Write};
use std::path::PathBuf;
use std::time::{Duration, Instant};

use headshot::tracker::DEFAULT_FOV_DEG;
use headshot_ort::now_ns;
use headstart_webcam::camera::{Camera, MfThread};
use headstart_webcam::log::Log;

mod tracking;

#[test]
#[ignore = "needs a webcam: set HEADSTART_LIVE_CAMERA and HEADSTART_LIVE_OUT"]
fn record_a_webcam() {
    let id = std::env::var("HEADSTART_LIVE_CAMERA").expect("HEADSTART_LIVE_CAMERA names the camera's symbolic link");
    let out = PathBuf::from(std::env::var("HEADSTART_LIVE_OUT").expect("HEADSTART_LIVE_OUT names the .hcr to write"));
    let seconds: u64 = std::env::var("HEADSTART_LIVE_SECONDS").map_or(60, |s| s.parse().expect("HEADSTART_LIVE_SECONDS is whole seconds"));
    let fov: f64 = std::env::var("HEADSTART_LIVE_FOV").map_or(DEFAULT_FOV_DEG, |s| s.parse().expect("HEADSTART_LIVE_FOV is degrees"));
    let state_dir = out.parent().expect("HEADSTART_LIVE_OUT has a folder").to_path_buf();

    let _mf = MfThread::init().unwrap();
    let log = Log::open(&out.with_extension("log")).unwrap();
    let mut camera = Camera::open(&id, &state_dir, &log, Default::default()).unwrap();
    let (w, h) = (camera.format.width as usize, camera.format.height as usize);
    let diag = ((w * w + h * h) as f64).sqrt();
    let focal = diag / (2.0 * (fov.to_radians() / 2.0).tan());
    let live = tracking::Tracking::start(fov);

    let mut file = BufWriter::new(File::create(&out).unwrap());
    for v in [0x48435231i32, 0, w as i32, h as i32] {
        file.write_all(&v.to_be_bytes()).unwrap();
    }
    let mut luma = Vec::new();
    let mut count = 0i32;
    let mut tracking = false;
    let started = Instant::now();
    let mut lost_at = None;
    let mut losses = 0;
    // Each frame's age when read, past the fastest delivery seen, printed every 10 s.
    let mut ages_ms = Vec::new();
    let mut window_at = Instant::now();
    println!("{} {}x{} at {:.1} fps, recording {seconds} s to {}", camera.name, w, h, camera.format.fps, out.display());
    while started.elapsed() < Duration::from_secs(seconds) {
        let Some(capture_ns) = camera.read(&mut luma, Duration::from_millis(500)).unwrap() else {
            println!("{:7.2} s: no picture for 0.5 s", started.elapsed().as_secs_f64());
            continue;
        };
        ages_ms.push((now_ns() - capture_ns) as f64 / 1e6);
        if window_at.elapsed() >= Duration::from_secs(10) {
            ages_ms.sort_by(f64::total_cmp);
            let at = |q: f64| ages_ms[((ages_ms.len() - 1) as f64 * q) as usize];
            println!(
                "{:7.2} s: {} frames in {:.1} s, age p50 {:.1} ms p95 {:.1} ms max {:.1} ms",
                started.elapsed().as_secs_f64(),
                ages_ms.len(),
                window_at.elapsed().as_secs_f64(),
                at(0.5),
                at(0.95),
                at(1.0)
            );
            ages_ms.clear();
            window_at = Instant::now();
        }
        file.write_all(&capture_ns.to_be_bytes()).unwrap();
        file.write_all(&focal.to_bits().to_be_bytes()).unwrap();
        file.write_all(&luma).unwrap();
        count += 1;
        live.session.push_frame(&luma, w, w, h, capture_ns).unwrap();
        let s = live.seen.lock().unwrap().status.clone();
        camera.after_frame(&luma, s.tracking).unwrap();
        if s.tracking != tracking {
            tracking = s.tracking;
            let t = started.elapsed().as_secs_f64();
            if tracking {
                let gap = lost_at.map_or(String::new(), |l: f64| format!(" after {:.2} s", t - l));
                println!("{t:7.2} s frame {count}: tracking{gap}");
            } else {
                losses += 1;
                lost_at = Some(t);
                println!(
                    "{t:7.2} s frame {count}: LOST, localizer {:.3} {:?}, exposure {:?}",
                    s.localizer_score, s.localizer, camera.exposure
                );
            }
        }
    }
    live.stop();
    file.flush().unwrap();
    let mut file = file.into_inner().unwrap();
    file.seek(SeekFrom::Start(4)).unwrap();
    file.write_all(&count.to_be_bytes()).unwrap();
    println!("{count} frames in {:.1} s, lost {losses} times", started.elapsed().as_secs_f64());
}
