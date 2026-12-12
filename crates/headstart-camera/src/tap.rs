// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Where the capture leaves its newest colour frame for the publisher. It holds one frame: a
//! newer one takes the place of one the publisher has not got to, so a slow viewer loses frames
//! and the capture never waits for it.

use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Condvar, Mutex};
use std::time::{Duration, Instant};

#[derive(Default)]
struct Slot {
    frame: Option<Vec<u8>>,
    /// Buffers done with, for the next frames.
    spare: Vec<Vec<u8>>,
}

/// One being filled, one waiting and one being published.
const SPARE: usize = 2;

#[derive(Default)]
pub struct Tap {
    wanted: AtomicBool,
    dropped: AtomicU64,
    slot: Mutex<Slot>,
    fresh: Condvar,
}

impl Tap {
    /// Whether a viewer is there to see a frame: without one the capture copies nothing.
    pub fn wanted(&self) -> bool {
        self.wanted.load(Ordering::Acquire)
    }

    pub fn set_wanted(&self, wanted: bool) {
        self.wanted.store(wanted, Ordering::Release);
    }

    /// Frames a newer one took the place of.
    pub fn dropped(&self) -> u64 {
        self.dropped.load(Ordering::Relaxed)
    }

    /// Has `fill` write the newest frame into a buffer an earlier one may have left its bytes in,
    /// where a viewer wants one. No lock is held meanwhile. An error leaves the waiting frame.
    pub fn offer<E>(&self, fill: impl FnOnce(&mut Vec<u8>) -> Result<(), E>) -> Result<(), E> {
        if !self.wanted() {
            return Ok(());
        }
        let mut buffer = self.slot.lock().expect("the shared camera's slot").spare.pop().unwrap_or_default();
        let filled = fill(&mut buffer);
        let mut slot = self.slot.lock().expect("the shared camera's slot");
        let done = match filled {
            Ok(()) => slot.frame.replace(buffer),
            Err(_) => Some(buffer),
        };
        if let Some(done) = done {
            if filled.is_ok() {
                self.dropped.fetch_add(1, Ordering::Relaxed);
            }
            slot.keep(done);
        }
        drop(slot);
        self.fresh.notify_one();
        filled
    }

    /// Waits up to `timeout` for a frame and takes it, leaving `done`, the last one taken, for
    /// the capture to fill again.
    pub fn take(&self, done: Vec<u8>, timeout: Duration) -> Option<Vec<u8>> {
        let deadline = Instant::now() + timeout;
        let mut slot = self.slot.lock().expect("the shared camera's slot");
        if done.capacity() > 0 {
            slot.keep(done);
        }
        loop {
            if let Some(frame) = slot.frame.take() {
                return Some(frame);
            }
            let left = deadline.checked_duration_since(Instant::now())?;
            slot = self.fresh.wait_timeout(slot, left).expect("the shared camera's slot").0;
        }
    }

    /// Lets a waiting frame go: one left from before a viewer came is old.
    pub fn clear(&self) {
        let mut slot = self.slot.lock().expect("the shared camera's slot");
        if let Some(old) = slot.frame.take() {
            slot.keep(old);
        }
    }
}

impl Slot {
    fn keep(&mut self, buffer: Vec<u8>) {
        if self.spare.len() < SPARE {
            self.spare.push(buffer);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::convert::Infallible;

    fn offer(tap: &Tap, n: u8) {
        tap.offer(|b| {
            b.clear();
            b.push(n);
            Ok::<(), Infallible>(())
        })
        .unwrap();
    }

    #[test]
    fn with_no_viewer_nothing_is_copied() {
        let tap = Tap::default();
        tap.offer(|_| -> Result<(), Infallible> { panic!("filled with nobody looking") }).unwrap();
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), None);
    }

    #[test]
    fn a_slow_viewer_gets_the_newest_frame_and_loses_the_rest() {
        let tap = Tap::default();
        tap.set_wanted(true);
        for n in 1..=100 {
            offer(&tap, n);
        }
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), Some(vec![100]));
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), None, "a frame is taken once");
        assert_eq!(tap.dropped(), 99);
    }

    #[test]
    fn a_viewer_that_never_takes_holds_up_neither_the_capture_nor_memory() {
        let tap = Tap::default();
        tap.set_wanted(true);
        let mut buffers = std::collections::HashSet::new();
        let started = Instant::now();
        for _ in 0..1000 {
            tap.offer(|b| {
                b.resize(64, 0);
                buffers.insert(b.as_ptr());
                Ok::<(), Infallible>(())
            })
            .unwrap();
        }
        assert!(started.elapsed() < Duration::from_secs(1));
        assert!(buffers.len() <= 3, "{} buffers for a viewer that takes nothing", buffers.len());
    }

    #[test]
    fn a_frame_that_could_not_be_filled_leaves_the_one_waiting() {
        let tap = Tap::default();
        tap.set_wanted(true);
        offer(&tap, 1);
        assert_eq!(tap.offer(|_| Err("torn")), Err("torn"));
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), Some(vec![1]));
    }

    #[test]
    fn a_waiting_publisher_is_woken_by_a_frame() {
        let tap = std::sync::Arc::new(Tap::default());
        tap.set_wanted(true);
        let waiting = {
            let tap = tap.clone();
            std::thread::spawn(move || tap.take(Vec::new(), Duration::from_secs(10)))
        };
        offer(&tap, 7);
        assert_eq!(waiting.join().unwrap(), Some(vec![7]));
    }
}
