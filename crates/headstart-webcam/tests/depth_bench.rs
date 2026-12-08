// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Measures the tracker's position output, depth above all, over recorded clips, and
//! compares the result with an earlier run.
//!
//!     HEADSTART_BENCH_MANIFEST=<manifest> HEADSTART_BENCH_OUT=<result.json>
//!     HEADSTART_BENCH_BASE=<an earlier result.json, optional>
//!     HEADSTART_BENCH_DUMP=<a folder, optional: each clip's poses per frame as <name>.csv>
//!     cargo test -p headstart-webcam --release --test depth_bench -- --ignored --nocapture
//!
//! Each manifest line is a clip:
//!
//!     truth <name> <clip.hcr> <truth.json>  measured head poses, one per frame: `rotation`, a
//!                                           3x3 matrix, and `translation`, mm, camera frame
//!     live <name> <clip.hcr>                a webcam recording, no truth
//!     frozen <name> <clip.hcr> <frame>      that frame repeated for 20 s with sensor noise: a
//!                                           head that does not move at all
//!     zoom <name> <clip.hcr> <frame>        that frame zoomed about the face by known steps,
//!                                           with sensor noise: a lean of known depth
//!
//! The frozen and zoom clips are built from one real frame, so their only motion is the
//! one put in. A zoom of the picture is a lean without its change of perspective, close to
//! a real one for a head a metre away moving a few centimetres.

use std::collections::BTreeMap;
use std::fs::File;
use std::io::{BufReader, Read};
use std::path::PathBuf;
use std::time::Instant;

use headshot::pose::Pose;
use headshot::tracker::Frame;
use serde_json::{json, Value};

mod common;
use common::Lockstep;

const HZ: f64 = 30.0;

struct Clip {
    w: usize,
    h: usize,
    frames: Vec<(i64, f64, Vec<u8>)>,
}

fn read_clip(path: &str) -> Clip {
    let mut r = BufReader::with_capacity(1 << 20, File::open(path).unwrap_or_else(|e| panic!("{path}: {e}")));
    let mut b4 = [0u8; 4];
    let mut i32_ = |r: &mut BufReader<File>| {
        r.read_exact(&mut b4).unwrap();
        i32::from_be_bytes(b4)
    };
    assert_eq!(i32_(&mut r), 0x48435231, "{path} is not an .hcr recording");
    let count = i32_(&mut r) as usize;
    let (w, h) = (i32_(&mut r) as usize, i32_(&mut r) as usize);
    let mut frames = Vec::with_capacity(count);
    let mut b8 = [0u8; 8];
    for _ in 0..count {
        r.read_exact(&mut b8).unwrap();
        let ts = i64::from_be_bytes(b8);
        r.read_exact(&mut b8).unwrap();
        let focal = f64::from_bits(u64::from_be_bytes(b8));
        let mut luma = vec![0u8; w * h];
        r.read_exact(&mut luma).unwrap();
        frames.push((ts, focal, luma));
    }
    Clip { w, h, frames }
}

/// One frame's output: the pose if one was published, and how long the tracker took.
struct Out {
    pose: Option<Pose>,
    ms: f64,
}

/// The tracker's region of interest on one frame: centre x, centre y and width.
type Roi = (f32, f32, f32);

/// Runs a fresh tracker over frames given as (capture ns, focal px, luma).
fn run<'a>(w: usize, h: usize, frames: impl Iterator<Item = (i64, f64, &'a [u8])>) -> (Vec<Out>, Vec<Option<Roi>>) {
    let mut tracker = Lockstep::new(&common::files(), 56.0, 0);
    let diag = ((w * w + h * h) as f64).sqrt();
    let mut out = Vec::new();
    let mut rois = Vec::new();
    for (ts, focal, luma) in frames {
        tracker.tracker.set_fov((2.0 * (diag / (2.0 * focal)).atan()).to_degrees());
        let t = Instant::now();
        let pose = tracker.process(&Frame { luma, width: w, height: h, capture_ns: ts });
        out.push(Out { pose, ms: t.elapsed().as_secs_f64() * 1000.0 });
        rois.push(tracker.tracker.diagnostics().roi.map(|r| (r.center_x(), r.center_y(), r.width())));
    }
    (out, rois)
}

fn median(v: &mut [f64]) -> f64 {
    assert!(!v.is_empty(), "median of nothing");
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    let n = v.len();
    if n % 2 == 1 { v[n / 2] } else { 0.5 * (v[n / 2 - 1] + v[n / 2]) }
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    assert!(!v.is_empty(), "percentile of nothing");
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

fn sd(v: &[f64]) -> f64 {
    let m = v.iter().sum::<f64>() / v.len() as f64;
    (v.iter().map(|x| (x - m) * (x - m)).sum::<f64>() / v.len() as f64).sqrt()
}

fn ptp(v: &[f64]) -> f64 {
    v.iter().cloned().fold(f64::MIN, f64::max) - v.iter().cloned().fold(f64::MAX, f64::min)
}

fn coverage(out: &[Out]) -> Value {
    let published = out.iter().filter(|o| o.pose.is_some()).count();
    let losses = out.windows(2).filter(|w| w[0].pose.is_some() && w[1].pose.is_none()).count();
    let mut ms: Vec<f64> = out.iter().map(|o| o.ms).collect();
    json!({ "frames": out.len(), "published": published, "losses": losses, "ms_mean": ms.iter().sum::<f64>() / ms.len() as f64, "ms_p95": pct(&mut ms, 0.95) })
}

/// Ranges and spreads of each output over consecutive published windows of `secs`.
fn windows(poses: &[Pose], secs: f64) -> Value {
    let n = (secs * HZ) as usize;
    let mut stats: BTreeMap<&str, Vec<f64>> = BTreeMap::new();
    let mut i = 0;
    while i + n <= poses.len() {
        let w = &poses[i..i + n];
        for (k, f) in [("z", (|p: &Pose| p.z) as fn(&Pose) -> f64), ("x", |p| p.x), ("y", |p| p.y), ("yaw", |p| p.yaw), ("pitch", |p| p.pitch), ("roll", |p| p.roll)] {
            let v: Vec<f64> = w.iter().map(f).collect();
            stats.entry(k).or_default().push(ptp(&v));
        }
        let z: Vec<f64> = w.iter().map(|p| p.z).collect();
        stats.entry("z_sd").or_default().push(sd(&z));
        i += n;
    }
    if stats.is_empty() {
        return Value::Null;
    }
    let mut o = serde_json::Map::new();
    o.insert("count".into(), json!(stats["z"].len()));
    for (k, mut v) in stats {
        o.insert(format!("{k}_median"), json!(median(&mut v.clone())));
        o.insert(format!("{k}_worst"), json!(pct(&mut v, 1.0)));
    }
    Value::Object(o)
}

/// Runs of published poses with no frame missing between them.
fn runs(out: &[Out]) -> Vec<Vec<Pose>> {
    let mut all = Vec::new();
    let mut cur = Vec::new();
    for o in out {
        match o.pose {
            Some(p) => cur.push(p),
            None if !cur.is_empty() => all.push(std::mem::take(&mut cur)),
            None => {}
        }
    }
    if !cur.is_empty() {
        all.push(cur);
    }
    all
}

/// The longest gap-free run's window stats.
fn still_stats(out: &[Out]) -> Value {
    let longest = runs(out).into_iter().max_by_key(|r| r.len()).unwrap_or_default();
    json!({ "1s": windows(&longest, 1.0), "5s": windows(&longest, 5.0), "20s": windows(&longest, 20.0) })
}

/// Windows over a live clip where the head's yaw and pitch held within 3 degrees: the head is
/// near still there, though not exactly.
fn live_still(out: &[Out], secs: f64) -> Value {
    let n = (secs * HZ) as usize;
    let mut z = Vec::new();
    for r in runs(out) {
        let mut i = 0;
        while i + n <= r.len() {
            let w = &r[i..i + n];
            let yaw: Vec<f64> = w.iter().map(|p| p.yaw).collect();
            let pitch: Vec<f64> = w.iter().map(|p| p.pitch).collect();
            if ptp(&yaw) < 3.0 && ptp(&pitch) < 3.0 {
                z.push(ptp(&w.iter().map(|p| p.z).collect::<Vec<_>>()));
                i += n;
            } else {
                i += n / 3;
            }
        }
    }
    if z.is_empty() {
        return Value::Null;
    }
    json!({ "count": z.len(), "z_median": median(&mut z.clone()), "z_worst": pct(&mut z, 1.0) })
}

fn rot_matrix(q: headshot::quat::Quat) -> [[f64; 3]; 3] {
    let (w, x, y, z) = (q.w as f64, q.x as f64, q.y as f64, q.z as f64);
    [
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y)],
        [2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x)],
        [2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y)],
    ]
}

type M3 = [[f64; 3]; 3];
fn mul(a: &M3, b: &M3) -> M3 {
    std::array::from_fn(|i| std::array::from_fn(|j| (0..3).map(|k| a[i][k] * b[k][j]).sum()))
}
fn tr(a: &M3) -> M3 {
    std::array::from_fn(|i| std::array::from_fn(|j| a[j][i]))
}
fn angle_deg(a: &M3) -> f64 {
    (((a[0][0] + a[1][1] + a[2][2] - 1.0) * 0.5).clamp(-1.0, 1.0)).acos().to_degrees()
}

/// The rotation nearest `m` (polar decomposition by Newton iteration).
fn nearest_rotation(m: &M3) -> M3 {
    let mut r = *m;
    for _ in 0..50 {
        let det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
        let inv_t: M3 = {
            let c = |i: usize, j: usize| {
                let (a, b) = ((i + 1) % 3, (i + 2) % 3);
                let (cc, d) = ((j + 1) % 3, (j + 2) % 3);
                r[a][cc] * r[b][d] - r[a][d] * r[b][cc]
            };
            std::array::from_fn(|i| std::array::from_fn(|j| c(i, j) / det))
        };
        r = std::array::from_fn(|i| std::array::from_fn(|j| 0.5 * (r[i][j] + inv_t[i][j])));
    }
    r
}

/// Rotation error against the truth after fitting the two fixed frame changes between
/// them (ours = A * truth * B), as the truth's own frames differ from ours. Median and p90 deg.
fn rotation_error(ours: &[M3], truth: &[M3]) -> (f64, f64) {
    let mut best = (f64::MAX, f64::MAX);
    for transpose in [false, true] {
        let t: Vec<M3> = truth.iter().map(|m| if transpose { tr(m) } else { *m }).collect();
        let mut a: M3 = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]];
        let mut b = a;
        for _ in 0..30 {
            let mut s = [[0.0; 3]; 3];
            for (o, g) in ours.iter().zip(&t) {
                let gb = mul(g, &b);
                let p = mul(o, &tr(&gb));
                for i in 0..3 {
                    for j in 0..3 {
                        s[i][j] += p[i][j];
                    }
                }
            }
            a = nearest_rotation(&s);
            let mut s = [[0.0; 3]; 3];
            for (o, g) in ours.iter().zip(&t) {
                let p = mul(&tr(&mul(&a, g)), o);
                for i in 0..3 {
                    for j in 0..3 {
                        s[i][j] += p[i][j];
                    }
                }
            }
            b = nearest_rotation(&s);
        }
        let mut e: Vec<f64> = ours.iter().zip(&t).map(|(o, g)| angle_deg(&mul(&tr(o), &mul(&a, &mul(g, &b))))).collect();
        let m = median(&mut e.clone());
        if m < best.0 {
            best = (m, pct(&mut e, 0.9));
        }
    }
    best
}

/// Least-squares a, b for y = a * x + b.
fn affine_fit(x: &[f64], y: &[f64]) -> (f64, f64) {
    let n = x.len() as f64;
    let (mx, my) = (x.iter().sum::<f64>() / n, y.iter().sum::<f64>() / n);
    let sxy: f64 = x.iter().zip(y).map(|(a, b)| (a - mx) * (b - my)).sum();
    let sxx: f64 = x.iter().map(|a| (a - mx) * (a - mx)).sum();
    let a = sxy / sxx;
    (a, my - a * mx)
}

fn moving_average(v: &[f64], half: usize) -> Vec<f64> {
    (0..v.len())
        .map(|i| {
            let (a, b) = (i.saturating_sub(half), (i + half + 1).min(v.len()));
            v[a..b].iter().sum::<f64>() / (b - a) as f64
        })
        .collect()
}

fn truth_scores(out: &[Out], truth_path: &str) -> Value {
    let truth: Vec<Value> = serde_json::from_reader(File::open(truth_path).unwrap()).unwrap();
    assert_eq!(truth.len(), out.len(), "{truth_path} has a pose per frame");
    let mut ours = Vec::new();
    let mut gt_t = Vec::new();
    let mut gt_r = Vec::new();
    let mut frame = Vec::new();
    for (i, (o, t)) in out.iter().zip(&truth).enumerate() {
        if let Some(p) = o.pose {
            frame.push(i);
            let tv: Vec<f64> = t["translation"].as_array().unwrap().iter().map(|v| v.as_f64().unwrap()).collect();
            let rv: M3 = std::array::from_fn(|i| std::array::from_fn(|j| t["rotation"][i][j].as_f64().unwrap()));
            ours.push(p);
            gt_t.push([tv[0] / 10.0, tv[1] / 10.0, tv[2] / 10.0]);
            gt_r.push(rv);
        }
    }
    if ours.len() < 30 {
        return json!({ "skipped": "fewer than 30 published frames" });
    }
    // Depth: one scale per clip (the head size we assume is not this person's), then the
    // log error, its slow part (a half-second average, so wander and turn-dependent bias
    // together) and its fast part (jitter). The slow part is averaged within each run of
    // published frames, never across a gap.
    let mut ratio: Vec<f64> = ours.iter().zip(&gt_t).map(|(p, g)| (g[2] / p.z).ln()).collect();
    let k = median(&mut ratio.clone());
    let e: Vec<f64> = ratio.iter_mut().map(|r| -(*r - k) * 100.0).collect();
    let mut slow = Vec::with_capacity(e.len());
    let mut run_start = 0;
    for i in 1..=e.len() {
        if i == e.len() || frame[i] != frame[i - 1] + 1 {
            slow.extend(moving_average(&e[run_start..i], 7));
            run_start = i;
        }
    }
    let fast: Vec<f64> = e.iter().zip(&slow).map(|(a, b)| a - b).collect();
    let rms = |v: &[f64]| (v.iter().map(|x| x * x).sum::<f64>() / v.len() as f64).sqrt();
    // Depth error by how far the head is turned.
    let mut bins: [Vec<f64>; 3] = Default::default();
    for (p, ev) in ours.iter().zip(&e) {
        let a = p.yaw.abs().max(p.pitch.abs());
        bins[if a < 10.0 { 0 } else if a < 25.0 { 1 } else { 2 }].push(*ev);
    }
    let bin = |v: &mut Vec<f64>| if v.len() >= 10 { json!(median(v)) } else { Value::Null };
    // Sideways and vertical: an affine fit per axis takes out sign, scale and origin.
    let xy = |f: fn(&Pose) -> f64, axis: usize| {
        let (x, y): (Vec<f64>, Vec<f64>) = ours.iter().zip(&gt_t).map(|(p, g)| (f(p), g[axis])).unzip();
        let (a, b) = affine_fit(&x, &y);
        rms(&x.iter().zip(&y).map(|(xv, yv)| a * xv + b - yv).collect::<Vec<_>>())
    };
    let (rot_med, rot_p90) = rotation_error(&ours.iter().map(|p| rot_matrix(p.quat)).collect::<Vec<_>>(), &gt_r);
    let mut abs_e: Vec<f64> = e.iter().map(|v| v.abs()).collect();
    json!({
        "depth_rms_pct": rms(&e),
        "depth_p90_pct": pct(&mut abs_e, 0.9),
        "depth_wander_rms_pct": rms(&slow),
        "depth_jitter_rms_pct": rms(&fast),
        "depth_bias_turn_lt10": bin(&mut bins[0]),
        "depth_bias_turn_10_25": bin(&mut bins[1]),
        "depth_bias_turn_gt25": bin(&mut bins[2]),
        "x_rms_cm": xy(|p| p.x, 0),
        "y_rms_cm": xy(|p| p.y, 1),
        "rot_median_deg": rot_med,
        "rot_p90_deg": rot_p90,
    })
}

/// A deterministic Gaussian source (xorshift + Box-Muller).
struct Noise(u64);
impl Noise {
    fn next(&mut self) -> f64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 >> 11) as f64 / (1u64 << 53) as f64
    }
    fn gauss(&mut self) -> f64 {
        let (a, b) = (self.next().max(1e-12), self.next());
        (-2.0 * a.ln()).sqrt() * (std::f64::consts::TAU * b).cos()
    }
}

/// The camera's own frame-to-frame noise, from the sd of frame differences over the 60
/// frames from `at`, halved in variance (a difference holds two frames' noise).
fn sensor_sigma(clip: &Clip, at: usize) -> f64 {
    let mut d = Vec::new();
    for i in at..(at + 60).min(clip.frames.len() - 1) {
        let (a, b) = (&clip.frames[i].2, &clip.frames[i + 1].2);
        // The top-left corner only, away from the head.
        for y in (0..clip.h / 4).step_by(3) {
            for x in (0..clip.w / 6).step_by(3) {
                d.push(a[y * clip.w + x] as f64 - b[y * clip.w + x] as f64);
            }
        }
    }
    sd(&d) / 2f64.sqrt()
}

/// `src` scaled by `s` about (cx, cy), bilinear, edges clamped.
fn zoomed(src: &[u8], w: usize, h: usize, cx: f64, cy: f64, s: f64, out: &mut [u8]) {
    for y in 0..h {
        let fy = cy + (y as f64 - cy) / s;
        let y0 = fy.floor();
        let ay = fy - y0;
        let (r0, r1) = ((y0 as i64).clamp(0, h as i64 - 1) as usize, (y0 as i64 + 1).clamp(0, h as i64 - 1) as usize);
        for x in 0..w {
            let fx = cx + (x as f64 - cx) / s;
            let x0 = fx.floor();
            let ax = fx - x0;
            let (c0, c1) = ((x0 as i64).clamp(0, w as i64 - 1) as usize, (x0 as i64 + 1).clamp(0, w as i64 - 1) as usize);
            let p = |r: usize, c: usize| src[r * w + c] as f64;
            let top = p(r0, c0) + (p(r0, c1) - p(r0, c0)) * ax;
            let bot = p(r1, c0) + (p(r1, c1) - p(r1, c0)) * ax;
            out[y * w + x] = (top + (bot - top) * ay).round().clamp(0.0, 255.0) as u8;
        }
    }
}

/// Builds a synthetic clip of `n` frames from frame `at`, each zoomed by `scale(i)` about
/// the face and given fresh sensor noise.
fn synthetic(clip: &Clip, at: usize, n: usize, centre: (f64, f64), scale: impl Fn(usize) -> f64) -> Vec<(i64, f64, Vec<u8>)> {
    let sigma = sensor_sigma(clip, at.saturating_sub(30));
    let (_, focal, base) = &clip.frames[at];
    let mut noise = Noise(0x9E3779B97F4A7C15);
    (0..n)
        .map(|i| {
            let mut img = vec![0u8; clip.w * clip.h];
            zoomed(base, clip.w, clip.h, centre.0, centre.1, scale(i), &mut img);
            for p in img.iter_mut() {
                *p = (*p as f64 + sigma * noise.gauss()).round().clamp(0.0, 255.0) as u8;
            }
            (10_000_000_000 + (i as f64 * 1e9 / HZ) as i64, *focal, img)
        })
        .collect()
}

/// Where the tracker puts the head in frame `at` of the clip, from a short run up to it.
fn face_centre(clip: &Clip, at: usize) -> (f64, f64) {
    let from = at.saturating_sub(60);
    let (_, rois) = run(clip.w, clip.h, clip.frames[from..=at].iter().map(|(t, f, l)| (*t, *f, l.as_slice())));
    let (cx, cy, _) = rois.last().unwrap().expect("the tracker holds the head at the chosen frame");
    (cx as f64, cy as f64)
}

/// The zoom profile: 3 s at 1, then steps to 1.06, 1, 0.94, 1, each eased over 0.3 s and
/// held 3 s. A 6% zoom is a 6% move towards the camera, 6 cm at a metre.
const ZOOM_STEPS: [f64; 5] = [1.0, 1.06, 1.0, 0.94, 1.0];
const ZOOM_HOLD: usize = 90;
const ZOOM_EASE: usize = 9;
fn zoom_scale(i: usize) -> f64 {
    let seg = (i / ZOOM_HOLD).min(ZOOM_STEPS.len() - 1);
    let t = i % ZOOM_HOLD;
    if seg == 0 || t >= ZOOM_EASE {
        return ZOOM_STEPS[seg];
    }
    let (a, b) = (ZOOM_STEPS[seg - 1], ZOOM_STEPS[seg]);
    let u = t as f64 / ZOOM_EASE as f64;
    a + (b - a) * (0.5 - 0.5 * (std::f64::consts::PI * u).cos())
}

fn zoom_metrics(out: &[Out]) -> Value {
    let z: Vec<Option<f64>> = out.iter().map(|o| o.pose.map(|p| p.z)).collect();
    // The reference depth: the last second of the first hold.
    let mut base: Vec<f64> = z[ZOOM_HOLD - 30..ZOOM_HOLD].iter().flatten().cloned().collect();
    if base.len() < 15 {
        return json!({ "skipped": "not tracked through the first hold" });
    }
    let z0 = median(&mut base);
    let mut steps = Vec::new();
    for seg in 1..ZOOM_STEPS.len() {
        let start = seg * ZOOM_HOLD;
        let (from, to) = (ZOOM_STEPS[seg - 1], ZOOM_STEPS[seg]);
        let (want_from, want) = (z0 / from, z0 / to);
        let span = want - want_from;
        // Error over the settled hold (from 1 s in), in % of depth.
        let settled: Vec<f64> = z[start + 30..start + ZOOM_HOLD].iter().flatten().map(|v| 100.0 * (v / want - 1.0)).collect();
        // Frames from the step's start to 90% of the way.
        let rise = (start..start + ZOOM_HOLD).find(|&i| z[i].is_some_and(|v| (v - want_from) / span >= 0.9)).map(|i| i - start);
        let overshoot = z[start..start + ZOOM_HOLD].iter().flatten().map(|v| (v - want_from) / span - 1.0).reduce(f64::max);
        steps.push(json!({
            "zoom": to,
            "settled_error_pct": if settled.is_empty() { Value::Null } else { json!(settled.iter().sum::<f64>() / settled.len() as f64) },
            "settled_range_pct": if settled.is_empty() { Value::Null } else { json!(ptp(&settled)) },
            "rise90_frames": rise,
            "overshoot_pct": overshoot.map(|o| 100.0 * o),
        }));
    }
    json!({ "steps": steps })
}

fn summarise(r: &Value) -> BTreeMap<String, f64> {
    let mut flat = BTreeMap::new();
    fn walk(prefix: String, v: &Value, flat: &mut BTreeMap<String, f64>) {
        match v {
            Value::Object(m) => m.iter().for_each(|(k, v)| walk(if prefix.is_empty() { k.clone() } else { format!("{prefix}.{k}") }, v, flat)),
            Value::Array(a) => a.iter().enumerate().for_each(|(i, v)| walk(format!("{prefix}.{i}"), v, flat)),
            Value::Number(n) => {
                flat.insert(prefix, n.as_f64().unwrap());
            }
            _ => {}
        }
    }
    walk(String::new(), r, &mut flat);
    flat
}

/// The truth clips' numbers pooled: the mean of each over the clips that have it (a turn bin
/// holds only clips with ten frames in it).
fn pool_truth(results: &serde_json::Map<String, Value>) -> Value {
    let mut sums: BTreeMap<String, (f64, usize)> = BTreeMap::new();
    for v in results.values() {
        if v["kind"] != "truth" {
            continue;
        }
        for (k, x) in summarise(v) {
            let e = sums.entry(k).or_insert((0.0, 0));
            e.0 += x;
            e.1 += 1;
        }
    }
    Value::Object(sums.into_iter().map(|(k, (s, n))| (k, json!(s / n as f64))).collect())
}

#[test]
#[ignore = "needs clips: set HEADSTART_BENCH_MANIFEST and HEADSTART_BENCH_OUT"]
fn depth_bench() {
    let manifest = std::fs::read_to_string(std::env::var("HEADSTART_BENCH_MANIFEST").expect("HEADSTART_BENCH_MANIFEST names the clip list")).unwrap();
    let out_path = std::env::var("HEADSTART_BENCH_OUT").expect("HEADSTART_BENCH_OUT names the result file");
    let mut results = serde_json::Map::new();
    for line in manifest.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')) {
        let f: Vec<&str> = line.split_whitespace().collect();
        let (kind, name, path) = (f[0], f[1], f[2]);
        let clip = read_clip(path);
        let t = Instant::now();
        let (mut r, out) = match kind {
            "truth" => {
                let (out, _) = run(clip.w, clip.h, clip.frames.iter().map(|(t, f, l)| (*t, *f, l.as_slice())));
                (json!({ "coverage": coverage(&out), "truth": truth_scores(&out, f[3]) }), out)
            }
            "live" => {
                let (out, _) = run(clip.w, clip.h, clip.frames.iter().map(|(t, f, l)| (*t, *f, l.as_slice())));
                (json!({ "coverage": coverage(&out), "near_still_1s": live_still(&out, 1.0), "near_still_5s": live_still(&out, 5.0) }), out)
            }
            "frozen" => {
                let at: usize = f[3].parse().unwrap();
                let frames = synthetic(&clip, at, (20.0 * HZ) as usize, face_centre(&clip, at), |_| 1.0);
                let (out, _) = run(clip.w, clip.h, frames.iter().map(|(t, f, l)| (*t, *f, l.as_slice())));
                (json!({ "coverage": coverage(&out), "still": still_stats(&out) }), out)
            }
            "zoom" => {
                let at: usize = f[3].parse().unwrap();
                let frames = synthetic(&clip, at, ZOOM_HOLD * ZOOM_STEPS.len(), face_centre(&clip, at), zoom_scale);
                let (out, _) = run(clip.w, clip.h, frames.iter().map(|(t, f, l)| (*t, *f, l.as_slice())));
                (json!({ "coverage": coverage(&out), "zoom": zoom_metrics(&out) }), out)
            }
            other => panic!("unknown clip kind {other} in the manifest"),
        };
        r["kind"] = json!(kind);
        println!("{name}: {:.1} s", t.elapsed().as_secs_f64());
        if let Ok(dir) = std::env::var("HEADSTART_BENCH_DUMP") {
            let mut csv = String::from("frame,published,x,y,z,yaw,pitch,roll\n");
            for (i, o) in out.iter().enumerate() {
                match o.pose {
                    Some(p) => csv += &format!("{i},1,{},{},{},{},{},{}\n", p.x, p.y, p.z, p.yaw, p.pitch, p.roll),
                    None => csv += &format!("{i},0,,,,,,\n"),
                }
            }
            std::fs::write(PathBuf::from(dir).join(format!("{name}.csv")), csv).unwrap();
        }
        results.insert(name.to_string(), r);
    }
    let pooled = pool_truth(&results);
    if pooled.as_object().is_some_and(|m| !m.is_empty()) {
        results.insert("truth_mean".into(), pooled);
    }
    let all = Value::Object(results);
    std::fs::write(&out_path, serde_json::to_string_pretty(&all).unwrap()).unwrap();

    let now = summarise(&all);
    let base = std::env::var("HEADSTART_BENCH_BASE").ok().map(|p| summarise(&serde_json::from_reader(File::open(p).unwrap()).unwrap()));
    for (k, v) in &now {
        let clip = k.split('.').next().expect("a key names its clip");
        if all[clip]["kind"] == "truth" {
            continue;
        }
        match base.as_ref().and_then(|b| b.get(k)) {
            Some(b) => println!("{k:60} {b:10.3} -> {v:10.3}"),
            None => println!("{k:60} {v:10.3}"),
        }
    }
}
