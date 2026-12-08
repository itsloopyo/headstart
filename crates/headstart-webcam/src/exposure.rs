// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! headcam-android's fixed-shutter exposure loop (ExposureController.kt), for a webcam's
//! UVC controls. The phone pins its shutter and chases brightness with sensor gain,
//! because the model is trained for noise, not blur: with auto exposure in an evening
//! room the phone's frames went to 42-83 ms, and past about 30 degrees of yaw the blurred
//! frames flipped the model into mirror answers and lost the face.
//!
//! A UVC exposure is 2^n seconds, so the shutter moves in doublings (or more, where the
//! camera's step is larger). No shutter is longer than half a frame: a LifeCam Studio at
//! 30 fps given 1/32 s sent every frame twice, 15 real frames a second, each blurred over
//! 31 ms (2026-11-06). The base is the longest step within the phone's 60 fps frame, 1/64 s,
//! or within half a frame where that is shorter, and the shortest the shutter goes is the
//! phone's 2 ms floor, 1/512 s. Gain is in the camera's own units and moves a sixteenth of
//! its range a step. A camera with no gain the session can set is left on its own auto
//! exposure: its shutter alone, held under half a frame, cannot brighten a room. A LifeCam
//! Studio run that way sent a picture far darker than the room (owner, 2026-11-08).

/// The base exposure, log2 seconds: 1/64 s, the longest step within 1/60 s.
pub const BASE_LOG2: i32 = -6;
/// The shortest, log2 seconds: 1/512 s, the phone's 2 ms.
pub const MIN_LOG2: i32 = -9;

const TARGET_LUMA: f64 = 100.0;
const LOW_LUMA: f64 = 70.0;
const HIGH_LUMA: f64 = 135.0;
const GAIN_STEPS: i32 = 16;

/// A camera control's range, in the camera's units.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Range {
    pub min: i32,
    pub max: i32,
    pub step: i32,
}

impl Range {
    fn check(&self, what: &str) -> Result<(), String> {
        if self.max < self.min || self.step <= 0 {
            return Err(format!("the camera reports its {what} as {}..{} in steps of {}", self.min, self.max, self.step));
        }
        Ok(())
    }

    /// The value on the camera's grid at or under `v`, within the range.
    fn snap(&self, v: i32) -> i32 {
        let v = v.clamp(self.min, self.max);
        self.min + (v - self.min) / self.step * self.step
    }
}

/// What to set the camera to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Setting {
    pub exposure_log2: i32,
    pub gain: i32,
}

struct Gain {
    range: Range,
    step: i32,
    value: i32,
}

pub struct Controller {
    /// The exposures the shutter may take, shortest first, log2 seconds.
    levels: Vec<i32>,
    base: usize,
    level: usize,
    gain: Gain,
    ema: Option<f64>,
}

impl Controller {
    /// `exposure` and `gain` (with its current value) as the camera reports them, and the
    /// frame interval of the format it runs. Err says why the camera's exposure cannot be
    /// run this way.
    pub fn new(exposure: Range, gain: (Range, i32), frame_s: f64) -> Result<Controller, String> {
        exposure.check("exposure range")?;
        let half_frame_log2 = (0.5 * frame_s).log2().floor() as i32;
        let base_log2 = BASE_LOG2.min(half_frame_log2);
        let base_value = exposure.snap(base_log2);
        if base_value > base_log2 {
            return Err(format!("its shortest exposure, 2^{} s, is longer than 2^{base_log2} s", exposure.min));
        }
        let (range, value) = gain;
        range.check("gain range")?;
        let step = range.snap(range.min + ((range.max - range.min) / GAIN_STEPS).max(range.step)) - range.min;
        let gain = Gain { range, step: step.max(range.step), value: range.snap(value) };
        let levels: Vec<i32> = (exposure.min..=base_value).filter(|&v| exposure.snap(v) == v && v >= MIN_LOG2.min(base_value)).collect();
        let base = levels.iter().rposition(|&v| v == base_value).expect("the base is on the grid and within the levels");
        Ok(Controller { levels, base, level: base, gain, ema: None })
    }

    pub fn setting(&self) -> Setting {
        Setting { exposure_log2: self.levels[self.level], gain: self.gain.value }
    }

    /// How much brighter the next level up is than `level`.
    fn factor(&self, level: usize) -> f64 {
        2f64.powi(self.levels[level + 1] - self.levels[level])
    }

    /// One centre-weighted mean luma, 0-255. Returns the new setting when it changed.
    pub fn on_luma(&mut self, luma: f64) -> Option<Setting> {
        let ema = self.ema.map_or(luma, |e| 0.5 * e + 0.5 * luma);
        self.ema = Some(ema);
        if (LOW_LUMA..=HIGH_LUMA).contains(&ema) {
            return None;
        }
        let before = self.setting();
        let i = self.level;
        let longer_fits = i + 1 < self.levels.len() && ema * self.factor(i) <= HIGH_LUMA;
        let shorter_fits = i > 0 && ema / self.factor(i - 1) >= LOW_LUMA;
        // The shutter goes back to its base before gain rises, and shortens only with the
        // gain at its floor. A step that would land outside the window is not taken, or it
        // would swap back and forth.
        let g = &mut self.gain;
        if ema < TARGET_LUMA {
            if i < self.base {
                if longer_fits {
                    self.level += 1;
                }
            } else if g.value < g.range.max {
                g.value = g.range.snap(g.value + g.step);
            }
        } else if g.value > g.range.min {
            g.value = g.range.snap(g.value - g.step);
        } else if shorter_fits {
            self.level -= 1;
        }
        let after = self.setting();
        if after == before {
            return None;
        }
        // The change takes a few frames to reach the sensor; judge it on fresh ones.
        self.ema = None;
        Some(after)
    }
}

/// The phone's sample: the mean of a 16 x 16 grid over the middle half of the frame,
/// where the face is, so a window or lamp at the edge does not drive the exposure.
pub fn centre_luma(luma: &[u8], w: usize, h: usize) -> f64 {
    let mut sum = 0u32;
    for gy in 0..16 {
        let row = (h / 4 + (h / 2) * gy / 16) * w;
        for gx in 0..16 {
            sum += luma[row + w / 4 + (w / 2) * gx / 16] as u32;
        }
    }
    sum as f64 / 256.0
}
