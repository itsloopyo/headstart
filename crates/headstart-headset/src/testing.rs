// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A made-up SteamVR and game, for tests.

use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::Duration;

use crate::head::Matrix;
use crate::picture::{Block, Picture, Pictures, Unread};
use crate::screen::{Event, Link, Refused, SteamVr, Worn, WIDTH};

pub const LEVEL: Matrix = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]];
/// Turned 90 degrees to the right of [`LEVEL`] and 10 cm to its left.
pub const TURNED: Matrix = [[0.0, 0.0, -1.0, -0.1], [0.0, 1.0, 0.0, 0.0], [1.0, 0.0, 0.0, 0.0]];

/// A [`Running`], where its headset is and where the screen in it was last placed, and the game
/// [`Playing`] there.
pub struct Seen {
    pub joined: AtomicBool,
    pub head: Mutex<Matrix>,
    pub placed: Mutex<Option<Matrix>>,
    /// The game shows no new frames: it loads, or is minimised.
    pub stands_still: AtomicBool,
    /// The game took its picture back.
    pub took_back: AtomicBool,
    frames: AtomicU64,
    /// Whether SteamVR leaves its callers waiting, and how many wait.
    hung: Mutex<(bool, usize)>,
    answers: Condvar,
}

impl Seen {
    /// Has every call to SteamVR wait until it is let go again. Waits for the first that does.
    pub fn hang(&self) {
        let mut hung = self.hung.lock().unwrap();
        hung.0 = true;
        let (hung, _) = self.answers.wait_timeout_while(hung, Duration::from_secs(30), |h| h.1 == 0).unwrap();
        assert!(hung.1 > 0, "nothing calls SteamVR");
    }

    pub fn answer_again(&self) {
        self.hung.lock().unwrap().0 = false;
        self.answers.notify_all();
    }

    fn answer(&self) {
        let mut hung = self.hung.lock().unwrap();
        if hung.0 {
            hung.1 += 1;
            self.answers.notify_all();
            hung = self.answers.wait_while(hung, |h| h.0).unwrap();
            hung.1 -= 1;
        }
    }
}

impl Default for Seen {
    fn default() -> Seen {
        Seen { joined: AtomicBool::new(false), head: Mutex::new(LEVEL), placed: Mutex::new(None), stands_still: AtomicBool::new(false), took_back: AtomicBool::new(false), frames: AtomicU64::new(1), hung: Mutex::default(), answers: Condvar::new() }
    }
}

/// A SteamVR that is always running, with a headset it tracks.
pub struct Running(pub Arc<Seen>);
pub struct Up(Arc<Seen>);

impl SteamVr for Running {
    type Link = Up;
    fn join(&mut self) -> Result<Up, Refused> {
        self.0.joined.store(true, Ordering::SeqCst);
        Ok(Up(self.0.clone()))
    }
}

impl Link for Up {
    fn event(&mut self) -> Option<Event> {
        self.0.answer();
        None
    }
    fn show(&mut self, _: &Picture) -> Result<(), String> {
        Ok(())
    }
    fn hide(&mut self) -> Result<(), String> {
        Ok(())
    }
    fn place(&mut self, at: &Matrix) -> Result<(), String> {
        *self.0.placed.lock().unwrap() = Some(*at);
        Ok(())
    }
    fn size(&mut self) -> Result<Option<(u32, u32)>, String> {
        Ok(Some((3840, 1080)))
    }
    fn height(&mut self) -> Result<f32, String> {
        Ok(WIDTH * 9.0 / 16.0)
    }
    fn set_dot_aspect(&mut self, _: f32) -> Result<(), String> {
        unreachable!("the height is right")
    }
    fn head(&mut self) -> Option<Matrix> {
        self.0.answer();
        Some(*self.0.head.lock().unwrap())
    }
    fn worn(&mut self) -> Worn {
        Worn::Yes
    }
}

impl Drop for Up {
    fn drop(&mut self) {
        self.0.joined.store(false, Ordering::SeqCst);
    }
}

/// A game whose every read finds a new frame, until it stands still.
pub struct Playing(pub Arc<Seen>);

impl Pictures for Playing {
    fn read(&mut self, _: u32) -> Result<Block, Unread> {
        if self.0.took_back.load(Ordering::SeqCst) {
            return Ok(Block::Empty);
        }
        let new = u64::from(!self.0.stands_still.load(Ordering::SeqCst));
        Ok(Block::Picture(Picture { handle: 7, width: 3840, height: 1080, frames: self.0.frames.fetch_add(new, Ordering::SeqCst) }))
    }
    fn keep(&mut self, _: &[u32]) {}
}
