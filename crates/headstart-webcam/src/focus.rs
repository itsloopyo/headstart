// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! When to hold a webcam's autofocus. Autofocus moves the lens while the head is tracked,
//! which changes the head's size in the picture and so its measured distance. The focus
//! is held once the head has been tracked for [`LOCK_AFTER`] and autofocus has left the
//! lens where it is for [`SETTLED_AFTER`], and handed back once the head has been gone for
//! [`RELEASE_AFTER`], so a new seat is focused on. A lens that steps one notch either way
//! and back counts as resting, so a camera whose autofocus dithers is still held.
//!
//! The settle wait matters: a LifeCam Studio in a dim room hunted through 16, 5, 17, 30
//! and 10 for about 4 s before resting on 10, the sharpest step for a head at 90 cm, and
//! a lock 1.5 s after the head was found froze it mid-hunt on a blurred step. That hunt is
//! why the hold outlasts a moment's lost lock (a turn away, a hand over the face): the owner
//! set the release at 5 s (2026-11-08).

use std::time::{Duration, Instant};

pub const LOCK_AFTER: Duration = Duration::from_millis(1500);
pub const SETTLED_AFTER: Duration = Duration::from_secs(1);
pub const RELEASE_AFTER: Duration = Duration::from_secs(5);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Act {
    /// Hold the lens at this position.
    Lock(i32),
    Release,
}

pub struct Hold {
    /// The camera's focus step: a move of one step either way still counts as resting.
    step: i32,
    /// Whether the head was tracked at the last tick, and since when.
    tracking_since: Option<(bool, Instant)>,
    /// The lens position autofocus last reported, and since when it has been there.
    lens_since: Option<(i32, Instant)>,
    locked: bool,
}

impl Hold {
    pub fn new(step: i32) -> Hold {
        Hold { step, tracking_since: None, lens_since: None, locked: false }
    }

    /// Called once a frame with whether the head is tracked and, on the frames where it
    /// was read while autofocus runs, where autofocus has the lens. Says what to do to the
    /// focus.
    pub fn tick(&mut self, tracking: bool, lens: Option<i32>, now: Instant) -> Option<Act> {
        let tracked_since = match self.tracking_since {
            Some((t, at)) if t == tracking => at,
            _ => {
                self.tracking_since = Some((tracking, now));
                now
            }
        };
        let held = now - tracked_since;
        if self.locked {
            if !tracking && held >= RELEASE_AFTER {
                self.locked = false;
                self.lens_since = None;
                return Some(Act::Release);
            }
            return None;
        }
        let lens = lens?;
        let lens_since = match self.lens_since {
            Some((v, at)) if (lens - v).abs() <= self.step => at,
            _ => {
                self.lens_since = Some((lens, now));
                now
            }
        };
        if tracking && held >= LOCK_AFTER && now - lens_since >= SETTLED_AFTER {
            self.locked = true;
            return Some(Act::Lock(lens));
        }
        None
    }
}
