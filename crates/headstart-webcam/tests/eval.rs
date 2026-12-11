// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Scores Headshot on recordings: how much of each clip it holds a head for, how often an
//! established track is lost and for how long, and how much a still head's pose shakes.
//!
//!     HEADSTART_EVAL_CLIPS=<a.hcr;b.hcr> HEADSTART_EVAL_STRIDE=<keep every Nth frame, default 1>
//!     HEADSTART_EVAL_DELAY=<frames the localizer's answer lands late, default 0>
//!     HEADSTART_EVAL_CSV=<folder for per-frame CSVs, optional>
//!     HEADSTART_EVAL_HOLD=<smoothing knob for the CSV's Headlock columns, default 0.75>
//!     HEADSTART_EVAL_ACCELA=<smoothing knob for the CSV's Accela columns, default 0.25>
//!     HEADSTART_EVAL_READS=<four, spread or all, the pose net reads a frame takes, default four as the app runs>
//!     cargo test -p headstart-webcam --release --test eval -- --ignored --nocapture

use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::PathBuf;

use headshot::headlock::{Headlock, HeadlockParams};
use headshot::smoothing::{Engine, Smoother, SmoothingParams};
use headshot::tracker::{Frame, PoseReads};
use headshot_ort::Files;

mod common;
use common::Lockstep;

fn files() -> Files {
    let files = common::files();
    Files { models: std::env::var_os("HEADSTART_EVAL_MODELS").map_or(files.models, PathBuf::from), ..files }
}

fn read<const N: usize>(r: &mut impl Read) -> [u8; N] {
    let mut b = [0; N];
    r.read_exact(&mut b).unwrap();
    b
}

#[test]
#[ignore = "needs recordings: set HEADSTART_EVAL_CLIPS"]
fn score_recordings() {
    let clips = std::env::var("HEADSTART_EVAL_CLIPS").expect("HEADSTART_EVAL_CLIPS lists .hcr clips separated by ;");
    let stride: usize = std::env::var("HEADSTART_EVAL_STRIDE").map_or(1, |s| s.parse().unwrap());
    let delay: u64 = std::env::var("HEADSTART_EVAL_DELAY").map_or(0, |s| s.parse().unwrap());
    let csv_dir = std::env::var_os("HEADSTART_EVAL_CSV").map(PathBuf::from);
    let reads = std::env::var("HEADSTART_EVAL_READS").map_or(PoseReads::default(), |s| PoseReads::from_name(&s).expect("HEADSTART_EVAL_READS is four, spread or all"));
    let headlock_params = HeadlockParams::new(std::env::var("HEADSTART_EVAL_HOLD").map_or(0.75, |s| s.parse().unwrap()), std::env::var("HEADSTART_EVAL_MOVES").map_or(0.0, |s| s.parse().unwrap()));
    for clip in clips.split(';').filter(|c| !c.is_empty()) {
        let mut input = BufReader::with_capacity(1 << 22, File::open(clip).unwrap());
        assert_eq!(i32::from_be_bytes(read(&mut input)), 0x48435231, "{clip} is not an .hcr recording");
        let count = i32::from_be_bytes(read(&mut input)) as usize;
        let (w, h) = (i32::from_be_bytes(read(&mut input)) as usize, i32::from_be_bytes(read(&mut input)) as usize);
        let mut tracker = Lockstep::new(&files(), 56.0, delay);
        tracker.tracker.set_pose_reads(reads);
        tracker.tracker.set_registering(true);
        let mut csv = csv_dir.as_ref().map(|d| {
            let name = PathBuf::from(clip).file_stem().unwrap().to_string_lossy().into_owned();
            let mut f = BufWriter::new(File::create(d.join(format!("{name}-s{stride}-d{delay}.csv"))).unwrap());
            writeln!(f, "frame,ns,published,yaw,pitch,roll,x,y,z,raw_yaw,raw_pitch,raw_roll,raw_x,raw_y,raw_z,motion,next_roi_l,next_roi_t,next_roi_r,next_roi_b,fdx,fdy,fls,fturn,hold_yaw,hold_pitch,hold_roll,hold_x,hold_y,hold_z,accela_yaw,accela_pitch,accela_roll,accela_x,accela_y,accela_z,reading_z").unwrap();
            f
        });
        let mut headlock = Headlock::default();
        let mut accela = Smoother::new(&SmoothingParams::from_knob(std::env::var("HEADSTART_EVAL_ACCELA").map_or(0.25, |s| s.parse().unwrap())));
        let mut luma = vec![0u8; w * h];
        let mut last_luma: Vec<u8> = Vec::new();
        let mut repeats = 0usize;
        let (mut fed, mut published, mut first_lock) = (0usize, 0usize, None);
        let (mut losses, mut gap, mut longest_gap, mut lost_frames) = (0usize, 0usize, 0usize, 0usize);
        let mut steps: Vec<f64> = Vec::new();
        let mut last: Option<[f64; 6]> = None;
        let started = std::time::Instant::now();
        let mut pose_ms = Vec::new();
        for index in 0..count {
            if index % stride != 0 {
                input.seek(SeekFrom::Current((16 + w * h) as i64)).unwrap();
                continue;
            }
            let ts = i64::from_be_bytes(read(&mut input));
            let focal = f64::from_bits(u64::from_be_bytes(read(&mut input)));
            input.read_exact(&mut luma).unwrap();
            // A camera's repeated frame publishes nothing new and is not a loss.
            let repeat = luma == last_luma;
            last_luma.clone_from(&luma);
            let diag = ((w * w + h * h) as f64).sqrt();
            tracker.tracker.set_fov((2.0 * (diag / (2.0 * focal)).atan()).to_degrees());
            let p = tracker.process(&Frame { luma: &luma, width: w, height: h, capture_ns: ts });
            fed += 1;
            if repeat {
                repeats += 1;
                continue;
            }
            if p.is_some() {
                pose_ms.push(tracker.tracker.status().pose_ms);
            }
            if let Some(f) = csv.as_mut() {
                match p {
                    Some(p) => {
                        let d = tracker.tracker.diagnostics();
                        let r = d.unsteadied.expect("a published pose was filtered");
                        let b = d.roi.expect("a published pose has a crop");
                        let fl = d.flow.map_or([f64::NAN; 4], |f| [f.dx, f.dy, f.log_scale, f.turn]);
                        let o = headlock.filter(&p, &tracker.tracker.signals(), &headlock_params);
                        let a = accela.filter(&p, p.capture_ns as f64 / 1e9, Engine::Accela);
                        writeln!(
                            f,
                            "{index},{ts},1,{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
                            p.yaw, p.pitch, p.roll, p.x, p.y, p.z, r.yaw, r.pitch, r.roll, r.x, r.y, r.z, d.motion, b.left, b.top, b.right, b.bottom, fl[0], fl[1], fl[2], fl[3], o.yaw, o.pitch, o.roll, o.x, o.y, o.z, a.yaw, a.pitch, a.roll, a.x, a.y, a.z, d.reading_z.map_or(String::new(), |z| z.to_string())
                        )
                        .unwrap()
                    }
                    None => writeln!(f, "{index},{ts},0,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,").unwrap(),
                }
            }
            match p {
                Some(p) => {
                    published += 1;
                    first_lock.get_or_insert(fed);
                    if gap > 0 {
                        longest_gap = longest_gap.max(gap);
                        gap = 0;
                    }
                    let now = [p.yaw, p.pitch, p.roll, p.x, p.y, p.z];
                    if let Some(prev) = last {
                        steps.push(((now[0] - prev[0]).powi(2) + (now[1] - prev[1]).powi(2) + (now[2] - prev[2]).powi(2)).sqrt());
                    }
                    last = Some(now);
                }
                None => {
                    if first_lock.is_some() {
                        if gap == 0 {
                            losses += 1;
                        }
                        gap += 1;
                        lost_frames += 1;
                    }
                    last = None;
                }
            }
        }
        longest_gap = longest_gap.max(gap);
        steps.sort_by(f64::total_cmp);
        pose_ms.sort_by(f32::total_cmp);
        let pct = |v: &[f64], q: f64| if v.is_empty() { f64::NAN } else { v[((v.len() - 1) as f64 * q) as usize] };
        println!(
            "EVAL {clip} stride {stride} delay {delay}: fed {fed}, repeats {repeats}, published {published}, first lock {:?}, losses {losses}, lost frames {lost_frames}, longest gap {longest_gap}, rot step p50 {:.3} p90 {:.3} deg, pose p50 {:.1} ms, {:.1} s",
            first_lock,
            pct(&steps, 0.5),
            pct(&steps, 0.9),
            pose_ms.get(pose_ms.len() / 2).copied().unwrap_or(f32::NAN),
            started.elapsed().as_secs_f64()
        );
    }
}
