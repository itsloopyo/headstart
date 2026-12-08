// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use headstart_webcam::exposure::{centre_luma, Controller, Range, Setting, BASE_LOG2, MIN_LOG2};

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
