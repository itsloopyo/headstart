// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Where the capture leaves its newest colour frame for the publisher. It holds one frame: a
//! newer one takes the place of one the publisher has not got to, so a slow viewer loses frames
//! and the capture never waits for it.

use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Condvar, Mutex};
use std::time::{Duration, Instant};

struct Slot<T> {
    frame: Option<T>,
    /// Frames done with, whose memory the next ones take.
    spare: Vec<T>,
}

/// One being filled, one waiting and one being published.
const SPARE: usize = 2;

pub struct Tap<T = Vec<u8>> {
    wanted: AtomicBool,
    dropped: AtomicU64,
    slot: Mutex<Slot<T>>,
    fresh: Condvar,
}

impl<T> Default for Tap<T> {
    fn default() -> Tap<T> {
        let slot = Slot { frame: None, spare: Vec::new() };
        Tap { wanted: AtomicBool::new(false), dropped: AtomicU64::new(0), slot: Mutex::new(slot), fresh: Condvar::new() }
    }
}

impl<T: Default> Tap<T> {
    /// Whether a viewer is there to see a frame: without one the capture copies nothing.
    pub fn wanted(&self) -> bool {
        self.wanted.load(Ordering::Acquire)
    }

    pub fn set_wanted(&self, wanted: bool) {
        self.wanted.store(wanted, Ordering::Release);
    }

    /// Frames a newer one took the place of, since this was last asked.
    pub fn dropped(&self) -> u64 {
        self.dropped.swap(0, Ordering::Relaxed)
    }

    /// Has `fill` write the newest frame over one done with, or over an empty one,
    /// where a viewer wants one. No lock is held meanwhile. An error leaves the waiting frame.
    pub fn offer<E>(&self, fill: impl FnOnce(&mut T) -> Result<(), E>) -> Result<(), E> {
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
    pub fn take(&self, done: T, timeout: Duration) -> Option<T> {
        let deadline = Instant::now() + timeout;
        let mut slot = self.slot.lock().expect("the shared camera's slot");
        slot.keep(done);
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

impl<T> Slot<T> {
    fn keep(&mut self, buffer: T) {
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
        let tap: Tap = Tap::default();
        tap.offer(|_| -> Result<(), Infallible> { panic!("filled with nobody looking") }).unwrap();
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), None);
    }

    #[test]
    fn a_slow_viewer_gets_the_newest_frame_and_loses_the_rest() {
        let tap: Tap = Tap::default();
        tap.set_wanted(true);
        for n in 1..=100 {
            offer(&tap, n);
        }
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), Some(vec![100]));
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), None, "a frame is taken once");
        assert_eq!(tap.dropped(), 99);
        assert_eq!(tap.dropped(), 0, "each session counts its own");
    }

    #[test]
    fn a_viewer_that_never_takes_holds_up_neither_the_capture_nor_memory() {
        let tap: Tap = Tap::default();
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
        let tap: Tap = Tap::default();
        tap.set_wanted(true);
        offer(&tap, 1);
        assert_eq!(tap.offer(|_| Err("torn")), Err("torn"));
        assert_eq!(tap.take(Vec::new(), Duration::ZERO), Some(vec![1]));
    }

    #[test]
    fn a_waiting_publisher_is_woken_by_a_frame() {
        let tap = std::sync::Arc::new(Tap::<Vec<u8>>::default());
        tap.set_wanted(true);
        let waiting = {
            let tap = tap.clone();
            std::thread::spawn(move || tap.take(Vec::new(), Duration::from_secs(10)))
        };
        offer(&tap, 7);
        assert_eq!(waiting.join().unwrap(), Some(vec![7]));
    }
}
