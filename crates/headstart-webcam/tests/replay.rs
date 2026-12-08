// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Runs the tracker over a headcam-android recording (.hcr) in its replay harness's lockstep
//! and writes the harness's CSV.
//!
//!     HEADSTART_REPLAY_HCR=<clip.hcr> HEADSTART_REPLAY_OUT=<out.csv>
//!     HEADSTART_REPLAY_ORT=<onnxruntime.dll> (optional, another ONNX Runtime build)
//!     cargo test -p headstart-webcam --release --test replay -- --ignored --nocapture

use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Write};
use std::path::PathBuf;

use headshot::pose::Pose;
use headshot::rect::Rect;
use headshot::tracker::Frame;
use headshot_ort::Files;

mod common;
use common::Lockstep;

fn files() -> Files {
    let files = common::files();
    Files { onnxruntime: std::env::var_os("HEADSTART_REPLAY_ORT").map_or(files.onnxruntime, PathBuf::from), ..files }
}

fn read_i32(r: &mut impl Read) -> i32 {
    let mut b = [0u8; 4];
    r.read_exact(&mut b).unwrap();
    i32::from_be_bytes(b)
}

fn read_i64(r: &mut impl Read) -> i64 {
    let mut b = [0u8; 8];
    r.read_exact(&mut b).unwrap();
    i64::from_be_bytes(b)
}

fn or_nan(v: Option<f32>) -> String {
    v.map_or("NaN".into(), |v| v.to_string())
}

#[test]
#[ignore = "needs a recording: set HEADSTART_REPLAY_HCR and HEADSTART_REPLAY_OUT"]
fn replay_recording() {
    let clip = std::env::var("HEADSTART_REPLAY_HCR").expect("HEADSTART_REPLAY_HCR names a .hcr clip");
    let out = std::env::var("HEADSTART_REPLAY_OUT").expect("HEADSTART_REPLAY_OUT names the CSV to write");
    let mut input = BufReader::with_capacity(1 << 20, File::open(&clip).unwrap());
    assert_eq!(read_i32(&mut input), 0x48435231, "not an .hcr recording");
    let count = read_i32(&mut input) as usize;
    let (w, h) = (read_i32(&mut input) as usize, read_i32(&mut input) as usize);
    let mut tracker = Lockstep::new(&files(), 56.0, 0);
    let mut csv = BufWriter::new(File::create(&out).unwrap());
    writeln!(csv, "frame,published,z,roll,roi,loc,vis,track_vis,roi_x,roi_y,yaw,pitch,qx,qy,qz,qw").unwrap();
    let mut luma = vec![0u8; w * h];
    let mut last = Pose::ZERO;
    let mut published_count = 0;
    let started = std::time::Instant::now();
    for index in 0..count {
        let ts = read_i64(&mut input);
        let focal = f64::from_bits(read_i64(&mut input) as u64);
        input.read_exact(&mut luma).unwrap();
        // headcam-android's updateCameraIntrinsics: the diagonal field of view.
        let diag = ((w * w + h * h) as f64).sqrt();
        tracker.tracker.set_fov((2.0 * (diag / (2.0 * focal)).atan()).to_degrees());
        let published = tracker.process(&Frame { luma: &luma, width: w, height: h, capture_ns: ts });
        if let Some(p) = published {
            last = p;
            published_count += 1;
        }
        let d = tracker.tracker.diagnostics();
        let q = last.quat;
        writeln!(
            csv,
            "{index},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
            published.is_some() as u8,
            last.z,
            last.roll,
            or_nan(d.roi.map(|r| r.width())),
            or_nan(d.localizer.map(|r| r.width())),
            d.landmark_visibility,
            d.track_visibility,
            or_nan(d.roi.as_ref().map(Rect::center_x)),
            or_nan(d.roi.as_ref().map(Rect::center_y)),
            last.yaw,
            last.pitch,
            q.x,
            q.y,
            q.z,
            q.w
        )
        .unwrap();
    }
    drop(csv);
    println!("{clip}: {published_count} of {count} frames published in {:.1} s", started.elapsed().as_secs_f64());
}
