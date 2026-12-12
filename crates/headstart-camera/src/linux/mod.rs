// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera on Linux: a v4l2loopback device with HeadStart's label, which setup makes and
//! HeadStart writes pictures to while it tracks. Every app that takes a webcam can read it.
//! HeadStart ships none of v4l2loopback, and writes to no device with another label: those are
//! OBS's or the player's own.

mod device;
mod picture;
pub mod setup;

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

pub use headshot_v4l2::Picture as Frame;

use crate::share::{Report, State, Why};
use crate::tap::Tap;
use crate::wire::Shape;
use device::Device;

/// The oldest v4l2loopback HeadStart uses. A viewer of 0.12.7 can map memory past its buffers.
pub const OLDEST: (u32, u32) = (0, 15);

/// How long a stalled webcam's last picture stands before it is sent again: apps take a camera
/// that sends nothing for longer as gone.
const REPEAT: Duration = Duration::from_millis(200);
const WAIT: Duration = Duration::from_millis(100);

#[derive(Clone, Default)]
pub struct Stopper(Arc<AtomicBool>);

impl Stopper {
    pub fn stop(&self) {
        self.0.store(true, Ordering::Release);
    }

    fn is_set(&self) -> bool {
        self.0.load(Ordering::Acquire)
    }
}

/// The version of the v4l2loopback that is loaded.
pub fn loaded_version() -> Option<String> {
    std::fs::read_to_string("/sys/module/v4l2loopback/version").ok().map(|v| v.trim().to_string())
}

/// Whether `version` ("0.15.3") is one HeadStart uses.
pub fn new_enough(version: &str) -> bool {
    let mut parts = version.split('.').map(|p| p.parse::<u32>().unwrap_or(0));
    (parts.next().unwrap_or(0), parts.next().unwrap_or(0)) >= OLDEST
}

/// Writes the frames left in `tap` to the camera while an app shows it, until `stop`.
pub fn publish(shape: Shape, tap: &Tap<Frame>, stop: &Stopper, report: &Report) -> Result<(), Why> {
    let version = loaded_version().ok_or(Why::NotSetUp)?;
    if !new_enough(&version) {
        return Err(Why::OldModule(version));
    }
    let mut device = Device::open(shape)?;
    device.write(&picture::black(device.size))?;
    report.is(State::Ready);
    let (mut frame, mut nv12, mut out) = (Frame::default(), Vec::new(), picture::black(device.size));
    let mut viewed = false;
    let mut unreadable = 0u64;
    let mut written = Instant::now();
    while !stop.is_set() {
        if !viewed {
            viewed = device.viewed()?;
            if !viewed {
                std::thread::sleep(WAIT);
            } else {
                tap.clear();
                tap.set_wanted(true);
                report.is(State::Viewing);
            }
            continue;
        }
        if !device.viewed()? {
            viewed = false;
            tap.set_wanted(false);
            report.is(State::Ready);
            // A viewer of another session's size kept the device at it.
            if device.size != (shape.width, shape.height) {
                drop(device);
                device = Device::open(shape)?;
            }
            out = picture::black(device.size);
            device.write(&out)?;
            continue;
        }
        if let Some(next) = tap.take(std::mem::take(&mut frame), WAIT) {
            frame = next;
            match frame.nv12(&mut nv12) {
                Ok(()) => picture::yuyv(&nv12, frame.size(), &mut out, device.size),
                Err(why) => {
                    if unreadable == 0 {
                        report.say(&format!("a frame could not be read in colour: {why}"));
                    }
                    unreadable += 1;
                    continue;
                }
            }
        } else if written.elapsed() < REPEAT {
            continue;
        }
        device.write(&out)?;
        written = Instant::now();
    }
    // What a viewer is left with is not the player's picture.
    device.write(&picture::black(device.size))?;
    let dropped = tap.dropped();
    if dropped > 0 || unreadable > 0 {
        report.say(&format!("HeadStart Camera left out {dropped} frames it was too slow for and {unreadable} it could not read"));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_v4l2loopback_with_the_memory_faults_fixed_is_used() {
        for version in ["0.15.0", "0.15.3", "0.16.0", "1.0.0", "0.15.4-3-g1234"] {
            assert!(new_enough(version), "{version}");
        }
        for version in ["0.12.7", "0.14.0", "0.13.2", "", "unknown"] {
            assert!(!new_enough(version), "{version}");
        }
    }
}
