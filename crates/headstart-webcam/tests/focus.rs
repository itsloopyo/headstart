// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::time::{Duration, Instant};

use headstart_webcam::focus::{Act, Hold, LOCK_AFTER, RELEASE_AFTER, SETTLED_AFTER};

const FRAME: Duration = Duration::from_millis(33);

/// Ticks `hold` every frame for `for_`, with the lens where `lens` puts it at each tick
/// (passed only while the focus is not held, as the camera does), returning what it asked
/// for.
fn ticks(hold: &mut Hold, held: &mut bool, t: &mut Instant, tracking: bool, for_: Duration, lens: impl Fn(usize) -> i32) -> Vec<Act> {
    let end = *t + for_;
    let mut acts = Vec::new();
    let mut i = 0;
    while *t < end {
        if let Some(a) = hold.tick(tracking, (!*held).then(|| lens(i)), *t) {
            *held = matches!(a, Act::Lock(_));
            acts.push(a);
        }
        *t += FRAME;
        i += 1;
    }
    acts
}

fn steady(at: i32) -> impl Fn(usize) -> i32 {
    move |_| at
}

/// The LifeCam's hunt, as read off it in a dim room: a new position every 800 ms, then 10.
fn hunting(i: usize) -> i32 {
    [16, 5, 17, 30, 10][(i / 24).min(4)]
}

#[test]
fn holds_once_the_head_is_tracked_and_the_lens_has_settled() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, LOCK_AFTER - FRAME * 3, steady(10)), vec![]);
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(5), steady(10)), vec![Act::Lock(10)]);
}

#[test]
fn waits_out_an_autofocus_hunt_and_holds_where_it_rests() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    let acts = ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(6), hunting);
    assert_eq!(acts, vec![Act::Lock(10)]);
}

#[test]
fn a_lens_that_keeps_moving_is_never_held() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    let moving = |i: usize| 2 * (i / (SETTLED_AFTER.as_millis() as usize / 33 - 2)) as i32;
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(10), moving), vec![]);
}

#[test]
fn a_moment_without_the_head_neither_releases_nor_restarts_the_hold() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(3), steady(10));
    assert!(held);
    assert_eq!(ticks(&mut h, &mut held, &mut t, false, RELEASE_AFTER - FRAME * 3, steady(10)), vec![]);
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(5), steady(10)), vec![]);
}

#[test]
fn hands_focus_back_when_the_head_is_gone_and_holds_again_on_return() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(3), steady(10));
    assert_eq!(ticks(&mut h, &mut held, &mut t, false, RELEASE_AFTER + Duration::from_secs(2), steady(10)), vec![Act::Release]);
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(6), hunting), vec![Act::Lock(10)]);
}

#[test]
fn a_flickering_track_never_holds() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    for _ in 0..20 {
        assert_eq!(ticks(&mut h, &mut held, &mut t, true, LOCK_AFTER / 2, steady(10)), vec![]);
        assert_eq!(ticks(&mut h, &mut held, &mut t, false, Duration::from_millis(100), steady(10)), vec![]);
    }
}

#[test]
fn a_lens_dithering_by_one_step_counts_as_resting() {
    let (mut h, mut held, mut t) = (Hold::new(1), false, Instant::now());
    let dither = |i: usize| 10 + (i / 3 % 2) as i32;
    assert_eq!(ticks(&mut h, &mut held, &mut t, true, Duration::from_secs(3), dither).len(), 1);
}

#[test]
fn holds_on_a_lens_read_only_every_fifth_frame() {
    let (mut h, mut t) = (Hold::new(1), Instant::now());
    let mut acts = Vec::new();
    for i in 0..90 {
        acts.extend(h.tick(true, (i % 5 == 0).then(|| hunting(i)), t));
        t += FRAME;
    }
    assert_eq!(acts, vec![]);
    for i in 90..200 {
        acts.extend(h.tick(true, (i % 5 == 0).then(|| hunting(i)), t));
        t += FRAME;
    }
    assert_eq!(acts, vec![Act::Lock(10)]);
}
