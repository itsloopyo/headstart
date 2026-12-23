// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A made-up SteamVR and game, for tests.

use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Arc;

use crate::head::Matrix;
use crate::picture::{Block, Picture, Pictures};
use crate::screen::{Event, Link, Refused, SteamVr, WIDTH};

/// What was done to a [`Running`].
#[derive(Default)]
pub struct Seen {
    pub joined: AtomicBool,
    pub recenters: AtomicUsize,
}

/// A SteamVR that is always running, with a headset turned 90 degrees right and leant 10 cm
/// left.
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
        None
    }
    fn show(&mut self, _: &Picture) -> Result<(), String> {
        Ok(())
    }
    fn hide(&mut self) -> Result<(), String> {
        Ok(())
    }
    fn place(&mut self) -> Result<(), String> {
        Ok(())
    }
    fn height(&mut self) -> Result<f32, String> {
        Ok(WIDTH * 9.0 / 16.0)
    }
    fn set_dot_aspect(&mut self, _: f32) -> Result<(), String> {
        unreachable!("the height is right")
    }
    fn head(&mut self) -> Option<Matrix> {
        Some([[0.0, 0.0, -1.0, -0.1], [0.0, 1.0, 0.0, 0.0], [1.0, 0.0, 0.0, 0.0]])
    }
    fn recenter(&mut self) {
        self.0.recenters.fetch_add(1, Ordering::SeqCst);
    }
}

impl Drop for Up {
    fn drop(&mut self) {
        self.0.joined.store(false, Ordering::SeqCst);
    }
}

/// A game whose every read finds a new frame.
#[derive(Default)]
pub struct Playing(u64);

impl Pictures for Playing {
    fn read(&mut self, _: u32) -> Result<Block, String> {
        self.0 += 1;
        Ok(Block::Picture(Picture { handle: 7, width: 3840, height: 1080, frames: self.0 }))
    }
    fn keep(&mut self, _: &[u32]) {}
}
