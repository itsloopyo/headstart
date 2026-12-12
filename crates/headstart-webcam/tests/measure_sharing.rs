// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What sharing the camera costs the tracking: runs the session's camera and tracker, switches
//! sharing on and off in turn, and prints for each turn the frames and poses a second, the time
//! from capture to pose and the processor time this process took. Leave an app showing
//! HeadStart Camera open to measure with a viewer.
//!
//!     HEADSTART_LIVE_CAMERA=<part of the camera's name> HEADSTART_MEASURE_TURNS=<default 6>
//!     HEADSTART_MEASURE_SECONDS=<of each turn, default 20> HEADSTART_LIVE_OUT=<folder for the log>
//!     cargo test -p headstart-webcam --release --test measure_sharing -- --ignored --nocapture

use std::path::PathBuf;
use std::sync::Arc;
use std::time::{Duration, Instant};

use headshot::tracker::{Frame, DEFAULT_FOV_DEG};
use headshot_ort::{now_ns, Files};
use headstart_camera::share::{Share, State};
use headstart_webcam::camera::{self, Camera, MfThread};
use headstart_webcam::live::LiveTracker;
use headstart_webcam::log::Log;

/// Processor seconds this process has used.
#[cfg(windows)]
fn cpu_seconds() -> f64 {
    use windows::Win32::Foundation::FILETIME;
    use windows::Win32::System::Threading::{GetCurrentProcess, GetProcessTimes};
    let mut t = [FILETIME::default(); 4];
    let [created, exited, kernel, user] = &mut t;
    unsafe { GetProcessTimes(GetCurrentProcess(), created, exited, kernel, user) }.unwrap();
    [t[2], t[3]].iter().map(|f| (u64::from(f.dwHighDateTime) << 32 | u64::from(f.dwLowDateTime)) as f64 / 1e7).sum()
}

#[cfg(not(windows))]
fn cpu_seconds() -> f64 {
    let mut t = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    assert_eq!(unsafe { libc::clock_gettime(libc::CLOCK_PROCESS_CPUTIME_ID, &mut t) }, 0);
    t.tv_sec as f64 + t.tv_nsec as f64 / 1e9
}

fn spread(mut ms: Vec<f64>) -> String {
    if ms.is_empty() {
        return "none".into();
    }
    ms.sort_by(f64::total_cmp);
    let at = |q: f64| ms[((ms.len() - 1) as f64 * q) as usize];
    format!("p50 {:5.1} p95 {:5.1} max {:5.1} ms", at(0.5), at(0.95), at(1.0))
}

#[test]
#[ignore = "needs a webcam, and HeadStart Camera set up"]
fn measure_sharing() {
    let number = |name: &str, or: u64| std::env::var(name).map_or(or, |s| s.parse().unwrap());
    let (turns, seconds) = (number("HEADSTART_MEASURE_TURNS", 6), number("HEADSTART_MEASURE_SECONDS", 20));
    let out = PathBuf::from(std::env::var("HEADSTART_LIVE_OUT").expect("HEADSTART_LIVE_OUT names a folder for the log"));
    let crate_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let files = Files {
        onnxruntime: crate_dir.join("../../vendor/onnxruntime").join(if cfg!(windows) { "win32-x64/onnxruntime.dll" } else { "linux-x64/libonnxruntime.so" }),
        models: crate_dir.join("../../headshot-runtime/models"),
    };
    let _mf = MfThread::init().unwrap();
    headstart_webcam::priority::raise_current_thread();
    let log = Log::open(&out.join("measure.log")).unwrap();
    let wanted = std::env::var("HEADSTART_LIVE_CAMERA").expect("HEADSTART_LIVE_CAMERA is part of the camera's name");
    let id = camera::list().unwrap().into_iter().find(|c| c.name.contains(&wanted)).expect("no camera of that name").id;
    let mut share = Share::new(Arc::new(|line: &str| println!("  {line}")));
    let mut camera = Camera::open(&id, &out, &log, share.tap()).unwrap();
    let mut live = LiveTracker::new(&files, DEFAULT_FOV_DEG).unwrap();
    let (w, h) = (camera.format.width as usize, camera.format.height as usize);
    println!("{} {w}x{h} at {:.1} fps, {:?}", camera.name, camera.format.fps, camera.exposure);
    let mut luma = Vec::new();
    for turn in 0..=turns {
        // The first is the nets and the exposure settling.
        let on = turn > 0 && turn % 2 == 0;
        if on {
            share.start(w as u32, h as u32, camera.format.fps);
        } else if share.is_on() {
            share.stop();
        }
        // Two seconds for the camera to be listed and its viewer to come back.
        let (mut started, mut cpu) = (Instant::now() + Duration::from_secs(2), None);
        let (mut frames, mut read_ms, mut pose_ms) = (0u32, Vec::new(), Vec::new());
        while started.elapsed() < Duration::from_secs(seconds) {
            let counted = Instant::now() >= started;
            if counted && cpu.is_none() {
                cpu = Some(cpu_seconds());
                started = Instant::now();
            }
            let Some(capture_ns) = camera.read(&mut luma, Duration::from_millis(500)).unwrap() else { continue };
            let read_at = now_ns();
            let pose = live.process(&Frame { luma: &luma, width: w, height: h, capture_ns }).unwrap();
            let done_at = now_ns();
            camera.after_frame(&luma, live.tracker.status().tracking).unwrap();
            if counted {
                frames += 1;
                read_ms.push((read_at - capture_ns) as f64 / 1e6);
                if pose.is_some() {
                    pose_ms.push((done_at - capture_ns) as f64 / 1e6);
                }
            }
        }
        let took = started.elapsed().as_secs_f64();
        let state = match share.state() {
            State::Off => "off".to_string(),
            State::Ready => "on, no viewer".to_string(),
            State::Viewing => "on, a viewer".to_string(),
            other => format!("{other:?}"),
        };
        println!(
            "{} {state:14} {:5.2} frames/s {:5.2} poses/s, capture to read {}, capture to pose {}, processor {:5.1}% of one core",
            if turn == 0 { "(settling)" } else { "          " },
            f64::from(frames) / took,
            pose_ms.len() as f64 / took,
            spread(read_ms),
            spread(pose_ms),
            100.0 * (cpu_seconds() - cpu.unwrap()) / took
        );
    }
    drop(share);
    camera.close().unwrap();
}
