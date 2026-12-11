// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Scores the output smoothing on the per-frame CSVs tests/eval.rs writes: how much each axis
//! wobbles while the head moves, how far each filter is behind the move, and how it answers a
//! move added to a still stretch of the recording.
//!
//!     HEADSTART_BENCH_CSV=<an eval CSV>
//!     HEADSTART_BENCH_PHASES=<name start end [axis ...], ...> in seconds from the first pose;
//!         the axes listed are the ones moved in that phase, whose delay is measured
//!     HEADSTART_BENCH_STILL=<start of a still stretch at least 4 s long, seconds from the first pose>,
//!         in which the face registers on every frame
//!     cargo test -p headstart-webcam --release --test wobble_bench -- --ignored --nocapture
//!
//! Wobble is the standard deviation of what is left of each axis after a quadratic fitted over
//! the 11 frames around each frame: at 30 frames a second, the part faster than about 3 Hz.
//! Delay is the shift, to the millisecond, that best lays the filter's output over a zero-lag
//! reference, the tracker's unsteadied pose smoothed by a quadratic fitted over the 9 frames
//! centred on each; one at the end of the range searched is printed with a > or <.

use std::collections::HashMap;

use headshot::flow::Flow;
use headshot::headlock::{Headlock, HeadlockParams, Signals};
use headshot::pose::Pose;
use headshot::quat::from_euler_yxz;
use headshot::smoothing::{Engine, Smoother, SmoothingParams};

const AXES: [&str; 6] = ["yaw", "pitch", "roll", "x", "y", "z"];

#[derive(Clone)]
struct Clip {
    ns: Vec<i64>,
    pose: Vec<[f64; 6]>,
    raw: Vec<[f64; 6]>,
    motion: Vec<f32>,
    flow: Vec<Option<Flow>>,
}

fn load(path: &str) -> Clip {
    let text = std::fs::read_to_string(path).unwrap_or_else(|e| panic!("{path}: {e}"));
    let mut lines = text.lines();
    let header: Vec<&str> = lines.next().expect("an eval CSV has a header").split(',').collect();
    let col = |name: &str| header.iter().position(|h| *h == name).unwrap_or_else(|| panic!("{path} has no {name} column"));
    let (published, ns, motion) = (col("published"), col("ns"), col("motion"));
    let pose_cols: Vec<usize> = AXES.iter().map(|a| col(a)).collect();
    let raw_cols: Vec<usize> = AXES.iter().map(|a| col(&format!("raw_{a}"))).collect();
    let flow_cols = [col("fdx"), col("fdy"), col("fls"), col("fturn")];
    let mut clip = Clip { ns: Vec::new(), pose: Vec::new(), raw: Vec::new(), motion: Vec::new(), flow: Vec::new() };
    for line in lines {
        let cells: Vec<&str> = line.split(',').collect();
        if cells[published] != "1" {
            continue;
        }
        let num = |i: usize| cells[i].parse::<f64>().unwrap_or_else(|e| panic!("{path}: {:?} in column {}: {e}", cells[i], header[i]));
        clip.ns.push(cells[ns].parse().unwrap_or_else(|e| panic!("{path}: {:?} in column ns: {e}", cells[ns])));
        clip.pose.push(std::array::from_fn(|i| num(pose_cols[i])));
        clip.raw.push(std::array::from_fn(|i| num(raw_cols[i])));
        clip.motion.push(num(motion) as f32);
        let f = flow_cols.map(num);
        clip.flow.push(f[0].is_finite().then_some(Flow { dx: f[0], dy: f[1], log_scale: f[2], turn: f[3] }));
    }
    assert!(clip.ns.len() > 100, "{path} has only {} published poses", clip.ns.len());
    clip
}

#[derive(Clone, Copy)]
enum Filter {
    /// The tracker's published pose, after [`headshot::steady`].
    Pose,
    Headlock(f64, f64),
    Accela(f64),
}

impl Filter {
    fn name(&self) -> String {
        match self {
            Filter::Pose => "tracker's pose".into(),
            Filter::Headlock(k, m) => format!("Headlock {:.0}%, moves {:.0}%", k * 100.0, m * 100.0),
            Filter::Accela(k) => format!("Accela {:.0}%", k * 100.0),
        }
    }

    fn run(&self, clip: &Clip) -> Vec<[f64; 6]> {
        let mut headlock = Headlock::default();
        let mut accela = Smoother::new(&SmoothingParams::from_knob(if let Filter::Accela(k) = self { *k } else { 0.0 }));
        (0..clip.ns.len())
            .map(|i| {
                let [yaw, pitch, roll, x, y, z] = clip.pose[i];
                let p = Pose { x, y, z, yaw, pitch, roll, quat: from_euler_yxz(yaw, pitch, roll), capture_ns: clip.ns[i] };
                let o = match self {
                    Filter::Pose => p,
                    Filter::Headlock(k, m) => headlock.filter(&p, &Signals { motion: clip.motion[i], flow: clip.flow[i], distance_cm: Some(clip.raw[i][5]) }, &HeadlockParams::new(*k, *m)),
                    Filter::Accela(_) => accela.filter(&p, clip.ns[i] as f64 / 1e9, Engine::Accela),
                };
                [o.yaw, o.pitch, o.roll, o.x, o.y, o.z]
            })
            .collect()
    }
}

/// The centre value of a quadratic fitted over the 2w + 1 values around `v[i]`.
fn local_quadratic(v: &[f64], i: usize, w: usize) -> f64 {
    let n = (2 * w + 1) as f64;
    let (mut sx2, mut sx4, mut sy, mut sx2y) = (0.0, 0.0, 0.0, 0.0);
    for k in 0..=2 * w {
        let x = k as f64 - w as f64;
        let y = v[i + k - w];
        sx2 += x * x;
        sx4 += x * x * x * x;
        sy += y;
        sx2y += x * x * y;
    }
    (sx4 * sy - sx2 * sx2y) / (n * sx4 - sx2 * sx2)
}

fn wobble(v: &[f64]) -> f64 {
    let r: Vec<f64> = (5..v.len().saturating_sub(5)).map(|i| v[i] - local_quadratic(v, i, 5)).collect();
    let mean = r.iter().sum::<f64>() / r.len() as f64;
    (r.iter().map(|e| (e - mean).powi(2)).sum::<f64>() / r.len() as f64).sqrt()
}

fn centred(v: &[f64]) -> Vec<f64> {
    (0..v.len()).map(|i| if i < 4 || i + 4 >= v.len() { v[i] } else { local_quadratic(v, i, 4) }).collect()
}

fn interp(t: &[f64], v: &[f64], at: f64) -> f64 {
    let k = t.partition_point(|&s| s < at).clamp(1, t.len() - 1);
    let f = (at - t[k - 1]) / (t[k] - t[k - 1]);
    v[k - 1] + f * (v[k] - v[k - 1])
}

/// The delay in milliseconds, -60 to 250, that best lays `out` over `reference`, a constant
/// offset allowed.
fn delay_ms(t: &[f64], reference: &[f64], out: &[f64]) -> f64 {
    let mut best = (0.0, f64::INFINITY);
    for step in -60..=250 {
        let tau = step as f64 / 1000.0;
        let e: Vec<f64> = (0..t.len()).filter(|&i| t[i] - tau >= t[0] && t[i] - tau <= t[t.len() - 1]).map(|i| out[i] - interp(t, reference, t[i] - tau)).collect();
        let mean = e.iter().sum::<f64>() / e.len() as f64;
        let err = e.iter().map(|v| (v - mean).powi(2)).sum::<f64>() / e.len() as f64;
        if err < best.1 {
            best = (step as f64, err);
        }
    }
    best.0
}

fn delay_text(ms: f64) -> String {
    match ms {
        m if m <= -60.0 => "<-60".into(),
        m if m >= 250.0 => ">250".into(),
        m => format!("{m:.0}"),
    }
}

struct Phase {
    name: String,
    start: f64,
    end: f64,
    moved: Vec<usize>,
}

fn phases() -> Vec<Phase> {
    let spec = std::env::var("HEADSTART_BENCH_PHASES").expect("HEADSTART_BENCH_PHASES lists the phases: name start end [moved axis ...], ...");
    spec.split(',')
        .map(|p| {
            let w: Vec<&str> = p.split_whitespace().collect();
            assert!(w.len() >= 3, "a phase is a name, a start and an end in seconds: {p:?}");
            let moved = w[3..].iter().map(|a| AXES.iter().position(|x| x == a).unwrap_or_else(|| panic!("{a} is not an axis"))).collect();
            let secs = |v: &str| v.parse::<f64>().unwrap_or_else(|e| panic!("{v:?} in phase {p:?}: {e}"));
            Phase { name: w[0].into(), start: secs(w[1]), end: secs(w[2]), moved }
        })
        .collect()
}

/// A move added to one axis of a still stretch, shaped as a smoothstep over `seconds`.
struct Move {
    name: &'static str,
    axis: usize,
    size: f64,
    seconds: f64,
    /// Whether the move is given the picture change of a moving head (0.03, past Headlock's
    /// moving threshold); a slow drift is given only its registered motion.
    seen: bool,
}

const MOVES: [Move; 7] = [
    Move { name: "yaw flick 10 deg in 0.1 s", axis: 0, size: 10.0, seconds: 0.1, seen: true },
    Move { name: "yaw turn 30 deg in 1 s", axis: 0, size: 30.0, seconds: 1.0, seen: true },
    Move { name: "yaw drift 6 deg in 2 s", axis: 0, size: 6.0, seconds: 2.0, seen: false },
    Move { name: "roll 10 deg in 0.5 s", axis: 2, size: 10.0, seconds: 0.5, seen: true },
    Move { name: "x lean 4 cm in 0.5 s", axis: 3, size: 4.0, seconds: 0.5, seen: true },
    Move { name: "z lean 5 cm in 0.5 s", axis: 5, size: 5.0, seconds: 0.5, seen: true },
    Move { name: "z drift 2 cm in 2 s", axis: 5, size: 2.0, seconds: 2.0, seen: false },
];

/// `clip` with `m` added from `start` seconds, its registered motion with it at the scale and
/// sign the owner's recording relates them: least squares fits of the smoothed pose's change
/// on the registered motion over owner1.hcr give -124 degrees of yaw per shift across the crop
/// on its turns and 21 cm of x on its leans (18 taken, as headlock.rs does); the face's turn is
/// roll; log scale is the change of depth over the depth.
fn with_move(clip: &Clip, t: &[f64], start: f64, m: &Move) -> (Clip, Vec<f64>) {
    let mut c = clip.clone();
    let added: Vec<f64> = t
        .iter()
        .map(|&s| {
            let u = ((s - start) / m.seconds).clamp(0.0, 1.0);
            m.size * u * u * (3.0 - 2.0 * u)
        })
        .collect();
    for i in 0..t.len() {
        c.pose[i][m.axis] += added[i];
        let step = added[i] - if i == 0 { 0.0 } else { added[i - 1] };
        if step == 0.0 {
            continue;
        }
        assert!(!c.motion[i].is_nan(), "the still stretch has no picture change at {:.2} s", t[i]);
        if m.seen {
            c.motion[i] = c.motion[i].max(0.03);
        }
        let f = c.flow[i].as_mut().unwrap_or_else(|| panic!("the face did not register at {:.2} s of the still stretch", t[i]));
        match m.axis {
            0 => f.dx -= step / 120.0,
            2 => f.turn += step.to_radians(),
            3 => f.dx += step / 18.0,
            5 => f.log_scale -= step / c.pose[i][5],
            _ => unreachable!("no move is added to {}", AXES[m.axis]),
        }
    }
    (c, added)
}

#[test]
#[ignore = "needs an eval CSV: set HEADSTART_BENCH_CSV"]
fn score_output_smoothing() {
    let path = std::env::var("HEADSTART_BENCH_CSV").expect("HEADSTART_BENCH_CSV names a CSV tests/eval.rs wrote");
    let clip = load(&path);
    let phases = phases();
    let still: f64 = std::env::var("HEADSTART_BENCH_STILL").expect("HEADSTART_BENCH_STILL gives the start of a still stretch").parse().unwrap();
    let filters = [Filter::Pose, Filter::Headlock(1.0, 1.0), Filter::Headlock(0.25, 0.25), Filter::Headlock(0.75, 0.0), Filter::Accela(0.25)];
    let t: Vec<f64> = clip.ns.iter().map(|&n| (n - clip.ns[0]) as f64 / 1e9).collect();
    let reference: Vec<Vec<f64>> = (0..6).map(|a| centred(&clip.raw.iter().map(|r| r[a]).collect::<Vec<_>>())).collect();
    let outputs: HashMap<String, Vec<[f64; 6]>> = filters.iter().map(|f| (f.name(), f.run(&clip))).collect();
    println!("{path}: {} poses over {:.1} s", clip.ns.len(), t[t.len() - 1]);
    for ph in &phases {
        assert!(ph.end <= t[t.len() - 1], "phase {} ends at {} s, past the clip's {:.1} s", ph.name, ph.end, t[t.len() - 1]);
        let idx: Vec<usize> = (0..t.len()).filter(|&i| t[i] >= ph.start && t[i] < ph.end).collect();
        assert!(idx.len() > 20, "phase {} has {} poses", ph.name, idx.len());
        println!("{} ({}-{} s): wobble, deg and cm{}", ph.name, ph.start, ph.end, if ph.moved.is_empty() { String::new() } else { "; delay behind the zero-lag pose, ms".into() });
        println!("    {:24} {}", "", AXES.map(|a| format!("{a:>6}")).join(" "));
        for f in &filters {
            let out = &outputs[&f.name()];
            let w: Vec<String> = (0..6).map(|a| format!("{:6.3}", wobble(&idx.iter().map(|&i| out[i][a]).collect::<Vec<_>>()))).collect();
            let ts: Vec<f64> = idx.iter().map(|&i| t[i]).collect();
            let d: Vec<String> = ph.moved.iter().map(|&a| format!("{} {}", AXES[a], delay_text(delay_ms(&ts, &idx.iter().map(|&i| reference[a][i]).collect::<Vec<_>>(), &idx.iter().map(|&i| out[i][a]).collect::<Vec<_>>())))).collect();
            if d.is_empty() {
                println!("    {:24} {}", f.name(), w.join(" "));
            } else {
                println!("    {:24} {} | {}", f.name(), w.join(" "), d.join(" "));
            }
        }
    }
    let start = still + 1.0;
    println!("moves added at {start} s: lag at half way (ms), peak past the move (% of it), off 1 s after it ends");
    println!("    {:26} {}", "", filters[1..].iter().map(|f| format!("{:^21}", f.name())).collect::<Vec<_>>().join(" | "));
    for m in &MOVES {
        let (moved, added) = with_move(&clip, &t, start, m);
        assert!(start + m.seconds + 1.0 <= t[t.len() - 1], "the clip ends before 1 s after {} does", m.name);
        let window: Vec<usize> = (0..t.len()).filter(|&i| t[i] >= start - 0.2 && t[i] <= start + m.seconds + 1.0).collect();
        let half = |v: &dyn Fn(usize) -> f64| {
            let k = window.iter().position(|&i| v(i) >= m.size / 2.0).expect("the move passes half way");
            let (a, b) = (window[k - 1], window[k]);
            t[a] + (m.size / 2.0 - v(a)) / (v(b) - v(a)) * (t[b] - t[a])
        };
        let cells: Vec<String> = filters[1..]
            .iter()
            .map(|f| {
                let (base, out) = (&outputs[&f.name()], f.run(&moved));
                let resp = |i: usize| out[i][m.axis] - base[i][m.axis];
                let lag = (half(&resp) - half(&|i| added[i])) * 1000.0;
                let over = (window.iter().map(|&i| resp(i)).fold(f64::NEG_INFINITY, f64::max) - m.size) / m.size * 100.0;
                let end = *window.last().unwrap();
                format!("{lag:5.0} {over:+6.1}% {:+6.2}", resp(end) - m.size)
            })
            .collect();
        println!("    {:26} {}", m.name, cells.join(" | "));
    }
}
