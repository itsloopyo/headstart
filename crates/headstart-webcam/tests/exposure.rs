// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use headstart_webcam::exposure::{centre_look, centre_luma, Controller, DarkAuto, Look, Range, Setting, Step, BASE_LOG2, MIN_LOG2};

/// The LifeCam Studio's exposure range, read off the camera.
const LIFECAM: Range = Range { min: -13, max: 0, step: 1 };
const GAIN: Range = Range { min: 0, max: 255, step: 1 };
const FRAME_30: f64 = 1.0 / 30.0;

/// Feeds `luma` until the controller changes its setting, or 10 samples pass.
fn settle(c: &mut Controller, luma: f64) -> Option<Setting> {
    (0..10).find_map(|_| c.on_luma(luma))
}

/// Every setting `luma` drives the controller through, until it stops.
fn run(c: &mut Controller, luma: f64) -> Vec<Setting> {
    std::iter::from_fn(|| settle(c, luma)).collect()
}

#[test]
fn starts_on_the_base_shutter() {
    let c = Controller::new(LIFECAM, (GAIN, 0), FRAME_30).unwrap();
    assert_eq!(c.setting(), Setting { exposure_log2: BASE_LOG2, gain: 0 });
}

#[test]
fn a_camera_that_cannot_expose_short_enough_is_refused() {
    assert!(Controller::new(Range { min: -5, max: 0, step: 1 }, (GAIN, 0), FRAME_30).is_err());
}

#[test]
fn a_malformed_range_is_refused_not_panicked_on() {
    assert!(Controller::new(Range { min: 0, max: -13, step: 1 }, (GAIN, 0), FRAME_30).is_err());
    assert!(Controller::new(LIFECAM, (Range { min: 10, max: 0, step: 1 }, 5), FRAME_30).is_err());
    assert!(Controller::new(LIFECAM, (Range { min: 0, max: 255, step: 0 }, 5), FRAME_30).is_err());
}

#[test]
fn a_dark_room_raises_the_gain_and_never_lengthens_the_shutter_past_the_base() {
    // Even at 15 fps, where 2^-5 s would fit within half a frame.
    let mut c = Controller::new(LIFECAM, (GAIN, 0), 1.0 / 15.0).unwrap();
    let steps = run(&mut c, 20.0);
    assert!(steps.iter().all(|s| s.exposure_log2 == BASE_LOG2));
    assert_eq!(steps.last().unwrap().gain, GAIN.max);
}

#[test]
fn a_fast_format_keeps_the_base_within_half_its_frame() {
    // Half of a 120 fps frame is 4.2 ms: 2^-8 s fits, 2^-7 does not.
    let c = Controller::new(LIFECAM, (GAIN, 0), 1.0 / 120.0).unwrap();
    assert_eq!(c.setting().exposure_log2, -8);
}

#[test]
fn a_bright_room_shortens_the_shutter_down_to_the_floor() {
    let mut c = Controller::new(LIFECAM, (GAIN, 0), FRAME_30).unwrap();
    let steps: Vec<i32> = run(&mut c, 250.0).iter().map(|s| s.exposure_log2).collect();
    assert_eq!(steps, (MIN_LOG2..BASE_LOG2).rev().collect::<Vec<_>>());
}

#[test]
fn a_step_that_would_leave_the_window_is_not_taken() {
    let mut c = Controller::new(LIFECAM, (GAIN, 0), FRAME_30).unwrap();
    // 136 is just bright, and half of it just dark: a step either way would swap back.
    assert_eq!(settle(&mut c, 136.0), None);
    settle(&mut c, 200.0).unwrap();
    assert_eq!(settle(&mut c, 68.0), None);
    assert_eq!(settle(&mut c, 60.0).unwrap().exposure_log2, BASE_LOG2);
}

#[test]
fn the_exposure_stays_on_the_cameras_grid() {
    let coarse = Range { min: -13, max: -1, step: 4 };
    let mut c = Controller::new(coarse, (GAIN, 0), FRAME_30).unwrap();
    // The base 2^-6 s is off the grid; the step under it is 2^-9 s, which is also the floor.
    assert_eq!(c.setting().exposure_log2, -9);
    assert_eq!(settle(&mut c, 250.0), None);
}

#[test]
fn gain_moves_on_its_grid_and_only_on_the_base_shutter() {
    let gain = Range { min: 0, max: 255, step: 4 };
    let mut c = Controller::new(LIFECAM, (gain, 66), FRAME_30).unwrap();
    assert_eq!(c.setting().gain, 64);
    let up = settle(&mut c, 40.0).unwrap();
    assert_eq!(up, Setting { exposure_log2: BASE_LOG2, gain: 76 });
    // Too bright: gain comes down to its floor before the shutter shortens.
    let mut last = c.setting();
    for s in run(&mut c, 250.0) {
        assert_eq!(s.gain % 4, 0);
        if s.exposure_log2 < BASE_LOG2 {
            assert_eq!(last.gain, 0);
        }
        last = s;
    }
    assert_eq!(last, Setting { exposure_log2: MIN_LOG2, gain: 0 });
    // Dark again: the shutter goes back to its base before any gain, and never past it.
    let dark = run(&mut c, 40.0);
    assert_eq!(dark[0], Setting { exposure_log2: MIN_LOG2 + 1, gain: 0 });
    assert!(dark.iter().all(|s| s.exposure_log2 <= BASE_LOG2));
    assert_eq!(dark.last().unwrap().gain, 252);
}

#[test]
fn a_new_setting_is_judged_on_fresh_frames() {
    let mut c = Controller::new(LIFECAM, (GAIN, 0), FRAME_30).unwrap();
    assert!(c.on_luma(250.0).is_some());
    // The EMA started over: one in-window sample after the change holds the setting.
    assert_eq!(c.on_luma(100.0), None);
    assert_eq!(c.setting().exposure_log2, BASE_LOG2 - 1);
}

#[test]
fn centre_luma_reads_only_the_middle_half() {
    let (w, h) = (64, 48);
    let mut luma = vec![255u8; w * h];
    for y in h / 4..3 * h / 4 {
        for x in w / 4..3 * w / 4 {
            luma[y * w + x] = 90;
        }
    }
    assert_eq!(centre_luma(&luma, w, h), 90.0);
}

/// The LifeCam Studio's brightness control under Linux, and the value it was found at.
const BRIGHTNESS: (Range, i32) = (Range { min: 30, max: 255, step: 1 }, 119);

/// A camera with no gain control, in a room that does not change.
struct Cam {
    watch: DarkAuto,
    auto: Look,
    /// The picture at 1/64 s and the brightness found.
    shutter: Look,
    /// What a brightness turns that picture into.
    lit: fn(Look, i32) -> Look,
    tried: Option<Setting>,
    tries: usize,
    /// The last look given: the first after a change still shows the setting before it.
    last: Option<Look>,
}

impl Cam {
    fn new(auto: Look, shutter: Look, lit: fn(Look, i32) -> Look) -> Cam {
        Cam { watch: DarkAuto::new(LIFECAM, Some(BRIGHTNESS), FRAME_30).unwrap(), auto, shutter, lit, tried: None, tries: 0, last: None }
    }

    /// Runs it for `looks` looks, or until the watch keeps the session's exposure.
    fn run(&mut self, looks: usize) -> Option<Controller> {
        for _ in 0..looks {
            let look = self.tried.map_or(self.auto, |s| (self.lit)(self.shutter, s.gain));
            match self.watch.on_look(self.last.take().unwrap_or(look)) {
                Some(Step::Try(s)) => {
                    self.tries += usize::from(self.tried.is_none());
                    (self.tried, self.last) = (Some(s), Some(look));
                }
                Some(Step::Keep(c)) => return Some(c),
                Some(Step::GiveBack) => (self.tried, self.last) = (None, Some(look)),
                None => {}
            }
        }
        None
    }
}

fn look(mean: f64, spread: f64) -> Look {
    Look { mean, spread }
}

fn as_gain(l: Look, brightness: i32) -> Look {
    let by = f64::from(brightness) / f64::from(BRIGHTNESS.1);
    look(l.mean * by, l.spread * by)
}

/// Adds to every pixel, and so lifts some detail out of the blacks.
fn as_offset(l: Look, brightness: i32) -> Look {
    let by = f64::from(brightness - BRIGHTNESS.1);
    look(l.mean + by, l.spread * (1.0 + by / 200.0))
}

#[test]
fn an_auto_exposure_that_lights_the_picture_is_left_alone() {
    let mut cam = Cam::new(look(45.0, 15.0), look(90.0, 60.0), as_gain);
    assert!(cam.run(200).is_none() && cam.tried.is_none());
}

#[test]
fn a_dark_auto_exposure_gives_way_to_the_shutter_with_brightness_as_its_gain() {
    let mut cam = Cam::new(look(9.0, 5.0), look(46.0, 22.0), as_gain);
    let mut c = cam.run(20).expect("the session's exposure is kept");
    assert_eq!(c.setting(), Setting { exposure_log2: BASE_LOG2, gain: 153 });
    let steps = run(&mut c, 20.0);
    assert!(steps.iter().all(|s| s.exposure_log2 == BASE_LOG2));
    assert_eq!(steps.last().unwrap().gain, 255);
    // Never under the value it was found at, where blacks are crushed.
    assert!(run(&mut c, 250.0).iter().all(|s| s.gain >= BRIGHTNESS.1));
}

#[test]
fn a_brightness_that_only_washes_the_picture_out_is_left_where_it_was() {
    let mut cam = Cam::new(look(9.0, 5.0), look(46.0, 22.0), as_offset);
    let mut c = cam.run(20).expect("the shutter alone is better");
    assert_eq!(c.setting(), Setting { exposure_log2: BASE_LOG2, gain: BRIGHTNESS.1 });
    assert!(run(&mut c, 20.0).is_empty());
}

#[test]
fn a_camera_with_no_brightness_control_still_gets_the_shutter() {
    let mut cam = Cam::new(look(9.0, 5.0), look(46.0, 22.0), |l, _| l);
    cam.watch = DarkAuto::new(LIFECAM, None, FRAME_30).unwrap();
    assert_eq!(cam.run(20).unwrap().setting().exposure_log2, BASE_LOG2);
}

#[test]
fn a_dark_room_auto_exposure_does_best_in_is_given_back_and_not_tried_again() {
    for shutter in [look(12.0, 6.0), look(60.0, 11.0)] {
        let mut cam = Cam::new(look(25.0, 12.0), shutter, as_offset);
        assert!(cam.run(400).is_none());
        assert_eq!((cam.tries, cam.tried), (1, None));
    }
}

#[test]
fn a_covered_lens_is_given_back_and_tried_again_once_there_is_light() {
    // Some cameras' black is 16.
    for (covered, lit) in [(0.5, 9.0), (16.0, 24.0)] {
        let mut cam = Cam::new(look(covered, 0.3), look(covered + 0.5, 0.8), as_gain);
        assert!(cam.run(50).is_none());
        assert_eq!((cam.tries, cam.tried), (1, None));
        (cam.auto, cam.shutter) = (look(lit, 5.0), look(46.0, 22.0));
        assert!(cam.run(20).is_some());
    }
}

#[test]
fn a_moment_s_dark_is_not_acted_on() {
    let mut cam = Cam::new(look(9.0, 5.0), look(46.0, 22.0), as_gain);
    for _ in 0..20 {
        assert!(cam.run(5).is_none() && cam.tried.is_none());
        assert!(cam.watch.on_look(look(100.0, 40.0)).is_none());
    }
}

#[test]
fn the_spread_is_how_far_the_middle_s_samples_lie_from_their_mean() {
    let (w, h) = (64, 48);
    let stripes: Vec<u8> = (0..w * h).map(|i| if i % w / 2 % 2 == 0 { 60 } else { 100 }).collect();
    assert_eq!(centre_look(&stripes, w, h), look(80.0, 20.0));
    assert_eq!(centre_look(&vec![7; w * h], w, h), look(7.0, 0.0));
}
