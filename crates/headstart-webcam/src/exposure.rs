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
//! Studio run that way sent a picture far darker than the room (owner, 2026-11-08). On Linux
//! [`DarkAuto`] watches that auto exposure, which some cameras get wrong.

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

/// The middle of a picture: its mean luma, and how far its samples lie from that on average,
/// which is the contrast a tracker has to see by.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Look {
    pub mean: f64,
    pub spread: f64,
}

impl Look {
    fn average(looks: &[Look]) -> Look {
        let n = looks.len() as f64;
        Look { mean: looks.iter().map(|l| l.mean).sum::<f64>() / n, spread: looks.iter().map(|l| l.spread).sum::<f64>() / n }
    }
}

/// An auto exposure under this mean has left the picture dark.
const DARK_LUMA: f64 = 40.0;
/// Dark looks in a row before anything is tried: longer than an auto exposure takes to settle.
const DARK_LOOKS: usize = 6;
/// Looks taken at each setting tried. The first is left out: the change may not be in it yet.
const TRY_LOOKS: usize = 3;
/// A gain raises the spread by as much as the mean. A control that adds the same to every
/// pixel raises it only by what it lifts out of the blacks, so the spread must grow by this
/// share of the mean's growth.
const GAIN_SHARE: f64 = 0.5;
/// How much the mean must grow for the control to have done anything.
const GAIN_MEAN: f64 = 1.03;
/// How much more contrast than auto exposure the session's shutter must give to be kept.
const BETTER_SPREAD: f64 = 1.5;
/// Less than this is sensor noise: a covered lens or a black room.
const LEAST_SPREAD: f64 = 3.0;

/// What [`DarkAuto`] asks of the camera.
pub enum Step {
    /// Take the exposure over, if it is not yet, and set this.
    Try(Setting),
    /// The session's own exposure is the better: it runs the camera from here on.
    Keep(Controller),
    /// Auto exposure was no worse: everything goes back to how it was found.
    GiveBack,
}

enum Phase {
    Auto,
    Shutter { auto: Look },
    Light { auto: Look, shutter: Look },
}

/// Watches a camera left on its own auto exposure for having no gain control, and where that
/// leaves the picture dark, tries the session's shutter. A LifeCam Studio's auto exposure
/// under Linux settled at a mean of 9 in a lamplit room where 1/64 s gave 46 (2026-12-15).
///
/// Its brightness control was a gain there, and took 1/64 s to 98. On another camera it may
/// only wash the picture out, so it stands in for the gain only where raising it raises the
/// contrast too. Nothing is judged by which camera it is.
pub struct DarkAuto {
    exposure: Range,
    /// The brightness control from the value it was found at up, or a range of that one value.
    light: Range,
    frame_s: f64,
    phase: Phase,
    looks: Vec<Look>,
    /// Auto exposure's mean when the shutter was last tried and given back.
    given_back_at: Option<f64>,
}

impl DarkAuto {
    /// `brightness` (with its current value) where the camera has such a control.
    pub fn new(exposure: Range, brightness: Option<(Range, i32)>, frame_s: f64) -> Result<DarkAuto, String> {
        let light = match brightness {
            Some((range, value)) => {
                range.check("brightness range")?;
                Range { min: value, ..range }
            }
            None => Range { min: 0, max: 0, step: 1 },
        };
        Controller::new(exposure, (light, light.min), frame_s)?;
        Ok(DarkAuto { exposure, light, frame_s, phase: Phase::Auto, looks: Vec::new(), given_back_at: None })
    }

    fn controller(&self, light: Range, value: i32) -> Controller {
        Controller::new(self.exposure, (light, value), self.frame_s).expect("`new` made one of the same ranges")
    }

    fn raised(&self) -> i32 {
        self.light.snap(self.light.min + (self.light.max - self.light.min) / 4)
    }

    pub fn on_look(&mut self, look: Look) -> Option<Step> {
        match self.phase {
            Phase::Auto => {
                // Given back once, it is tried again only when there is more light to work with.
                let no_lighter = self.given_back_at.is_some_and(|m| look.mean < 1.25 * m + 2.0);
                if look.mean >= DARK_LUMA || no_lighter {
                    self.looks.clear();
                    return None;
                }
                self.looks.push(look);
                if self.looks.len() < DARK_LOOKS {
                    return None;
                }
                let auto = Look::average(&self.looks[DARK_LOOKS - (TRY_LOOKS - 1)..]);
                self.looks.clear();
                self.phase = Phase::Shutter { auto };
                Some(Step::Try(self.controller(self.light, self.light.min).setting()))
            }
            Phase::Shutter { auto } => {
                let shutter = self.tried(look)?;
                if self.raised() == self.light.min {
                    return Some(self.verdict(auto, shutter, false));
                }
                self.phase = Phase::Light { auto, shutter };
                Some(Step::Try(self.controller(self.light, self.raised()).setting()))
            }
            Phase::Light { auto, shutter } => {
                let lit = self.tried(look)?;
                let (mean, spread) = (lit.mean / shutter.mean, lit.spread / shutter.spread);
                let gain = mean >= GAIN_MEAN && spread - 1.0 >= GAIN_SHARE * (mean - 1.0);
                Some(self.verdict(auto, if gain { lit } else { shutter }, gain))
            }
        }
    }

    /// The look of the setting being tried, once there are enough.
    fn tried(&mut self, look: Look) -> Option<Look> {
        self.looks.push(look);
        if self.looks.len() < TRY_LOOKS {
            return None;
        }
        let out = Look::average(&self.looks[1..]);
        self.looks.clear();
        Some(out)
    }

    fn verdict(&mut self, auto: Look, ours: Look, gain: bool) -> Step {
        if ours.mean > auto.mean && ours.spread >= (BETTER_SPREAD * auto.spread).max(LEAST_SPREAD) {
            return Step::Keep(if gain {
                self.controller(self.light, self.raised())
            } else {
                self.controller(Range { max: self.light.min, ..self.light }, self.light.min)
            });
        }
        self.phase = Phase::Auto;
        self.given_back_at = Some(auto.mean);
        Step::GiveBack
    }
}

/// The phone's sample: the mean of a 16 x 16 grid over the middle half of the frame,
/// where the face is, so a window or lamp at the edge does not drive the exposure.
pub fn centre_luma(luma: &[u8], w: usize, h: usize) -> f64 {
    centre(luma, w, h).map(f64::from).sum::<f64>() / 256.0
}

/// [`centre_luma`]'s samples, with their spread.
pub fn centre_look(luma: &[u8], w: usize, h: usize) -> Look {
    let mean = centre_luma(luma, w, h);
    Look { mean, spread: centre(luma, w, h).map(|v| (f64::from(v) - mean).abs()).sum::<f64>() / 256.0 }
}

fn centre(luma: &[u8], w: usize, h: usize) -> impl Iterator<Item = u8> + '_ {
    (0..256).map(move |i| luma[(h / 4 + (h / 2) * (i / 16) / 16) * w + w / 4 + (w / 2) * (i % 16) / 16])
}
