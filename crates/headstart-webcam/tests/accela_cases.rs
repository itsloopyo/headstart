// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! cameraunlock-core's data/accela-cases.json holds core's C++ and C# Accela filters to
//! this one: input poses with their times and an amount, and the outputs this filter gives.
//! The cases are made here; with ACCELA_CASES_WRITE set to a path, the test writes the
//! file there instead of checking the one in core.

// The fixture holds each output to the bit as Windows' maths library gives it, and glibc's
// differs from it in the last bit of some.
#![cfg(windows)]

use std::path::Path;

use headshot::pose::Pose;
use headshot::quat::from_euler_yxz;
use headshot::smoothing::{Engine, SmoothingParams, Smoother};
use serde_json::{json, Value};

/// yaw, pitch, roll in degrees, x, y, z, time in seconds.
type Sample = [f64; 7];

struct Case {
    name: &'static str,
    amount: f64,
    samples: Vec<Sample>,
}

fn ramp(from: f64, step: f64, n: usize, f: impl Fn(usize) -> [f64; 6]) -> Vec<Sample> {
    (0..n)
        .map(|i| {
            let p = f(i);
            [p[0], p[1], p[2], p[3], p[4], p[5], from + step * i as f64]
        })
        .collect()
}

fn cases() -> Vec<Case> {
    let hz60 = 1.0 / 60.0;
    let hz30 = 1.0 / 30.0;
    vec![
        Case {
            name: "a slow yaw turn at 60 Hz",
            amount: 0.75,
            samples: ramp(1.0, hz60, 40, |i| [(i.min(25) as f64) * 0.08, 0.0, 0.0, 0.0, 0.0, 0.0]),
        },
        Case {
            name: "a large yaw step, then held",
            amount: 0.75,
            samples: ramp(1.0, hz60, 30, |i| [if i < 3 { 0.0 } else { 30.0 }, 0.0, 0.0, 0.0, 0.0, 0.0]),
        },
        Case {
            name: "every axis moving at once",
            amount: 0.3,
            samples: ramp(2.5, hz60, 45, |i| {
                let t = i as f64 * hz60;
                [
                    20.0 * (t * 2.1).sin(),
                    -12.0 * (t * 1.7).sin(),
                    6.0 * (t * 3.3).cos() - 6.0,
                    4.0 * (t * 1.3).sin(),
                    -2.5 * (t * 0.9).sin(),
                    3.0 * (t * 2.6).sin(),
                ]
            }),
        },
        Case {
            name: "30 Hz with gaps the filter crosses in steps and caps",
            amount: 0.75,
            samples: {
                let mut s = ramp(1.0, hz30, 12, |i| [i as f64 * 0.9, i as f64 * -0.4, 0.0, i as f64 * 0.1, 0.0, i as f64 * -0.2]);
                let last = s[s.len() - 1];
                s.push([last[0] + 5.0, last[1] - 2.0, 1.0, last[3] + 0.6, 0.3, last[5] - 0.8, last[6] + 0.05]);
                s.push([last[0] + 9.0, last[1] - 3.0, 2.0, last[3] + 1.0, 0.5, last[5] - 1.2, last[6] + 0.25]);
                s.push([last[0] + 9.0, last[1] - 3.0, 2.0, last[3] + 1.0, 0.5, last[5] - 1.2, last[6] + 0.25 + hz30]);
                s
            },
        },
        Case {
            name: "a repeated time gives the last output",
            amount: 0.75,
            samples: vec![
                [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0],
                [3.0, 1.0, 0.5, 0.2, 0.1, 0.4, 1.0 + hz60],
                [6.0, 2.0, 1.0, 0.4, 0.2, 0.8, 1.0 + hz60],
                [6.0, 2.0, 1.0, 0.4, 0.2, 0.8, 1.0 + 2.0 * hz60],
            ],
        },
        Case {
            name: "the lightest amount",
            amount: 0.0,
            samples: ramp(1.0, hz60, 20, |i| [(i as f64) * 0.5, (i as f64) * 0.2, 0.0, (i as f64) * 0.05, 0.0, 0.0]),
        },
        Case {
            name: "the heaviest amount",
            amount: 1.0,
            samples: ramp(1.0, hz60, 20, |i| [(i as f64) * 0.5, (i as f64) * 0.2, 0.0, (i as f64) * 0.05, 0.0, 0.0]),
        },
        Case {
            name: "a turn past 180 degrees of yaw",
            amount: 0.5,
            samples: ramp(1.0, hz60, 30, |i| {
                let yaw = 170.0 + i as f64 * 0.8;
                [if yaw > 180.0 { yaw - 360.0 } else { yaw }, 5.0, 0.0, 0.0, 0.0, 0.0]
            }),
        },
    ]
}

fn run(case: &Case) -> Vec<[f64; 6]> {
    let mut smoother = Smoother::new(&SmoothingParams::from_knob(case.amount));
    case.samples
        .iter()
        .map(|s| {
            let pose = Pose { x: s[3], y: s[4], z: s[5], yaw: s[0], pitch: s[1], roll: s[2], quat: from_euler_yxz(s[0], s[1], s[2]), capture_ns: 0 };
            let out = smoother.filter(&pose, s[6], Engine::Accela);
            [out.yaw, out.pitch, out.roll, out.x, out.y, out.z]
        })
        .collect()
}

fn document() -> Value {
    let cases: Vec<Value> = cases()
        .iter()
        .map(|c| {
            json!({
                "name": c.name,
                "amount": c.amount,
                "samples": c.samples.iter().zip(run(c)).map(|(s, o)| json!({
                    "time": s[6],
                    "input": { "yaw": s[0], "pitch": s[1], "roll": s[2], "x": s[3], "y": s[4], "z": s[5] },
                    "output": { "yaw": o[0], "pitch": o[1], "roll": o[2], "x": o[3], "y": o[4], "z": o[5] },
                })).collect::<Vec<_>>(),
            })
        })
        .collect();
    json!({
        "about": "Headstart's Accela filter (headstart-webcam smoothing.rs, from headcam-android and opentrack's filter-accela by Stanislaw Halik, ISC) on these inputs. Core's C++ and C# AccelaFilter match the outputs. Made by headstart-webcam's accela_cases test with ACCELA_CASES_WRITE set; do not edit by hand.",
        "units": "yaw, pitch and roll in degrees; x, y and z in the tracker's unit; time in seconds",
        "cases": cases,
    })
}

#[test]
fn the_filter_gives_the_outputs_in_core_s_fixture() {
    let ours = serde_json::to_string_pretty(&document()).unwrap() + "\n";
    if let Ok(out) = std::env::var("ACCELA_CASES_WRITE") {
        std::fs::write(&out, ours).unwrap_or_else(|e| panic!("writing {out}: {e}"));
        return;
    }
    // Compared as text: serde_json's default number parsing can land a digit off the value
    // written, and the fixture holds every output to the bit.
    let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../cameraunlock-core/data/accela-cases.json");
    let text = std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("reading {}: {e}", path.display()));
    assert!(text.replace("\r\n", "\n") == ours, "{} no longer matches this filter", path.display());
}
