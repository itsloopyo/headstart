// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The game's pictures against the headset's frames: how long one is waited for, and how many were shown.

use std::time::Duration;

/// How much of the headset's frame a picture that is not there yet is waited for: one part in this many. A game at the
/// headset's rate whose pictures take about a whole frame, or two, has them done close to the moment they are looked for.
/// Without the wait, one that comes just too late has the last shown twice, and is thrown away for the one after it. With it, one
/// that comes in this time is shown at once, and one that comes later is shown in the next frame, as are all after it until one is
/// early. So what a game wavers by, short of this, does not take it to and fro between the two.
const PARTS: u32 = 3;
/// A wait of a smaller part does no good any more.
const PARTS_AT_MOST: u32 = 12;
/// This many frames missed after a wait, within so many frames, are too many.
const MISSED_AT_MOST: u32 = 5;
const JUDGED_BY: u32 = 900;

#[derive(Default)]
struct Frames {
    all: u32,
    missed: u32,
}

/// The wait, which is given up by halves where the headset misses frames for it. How late a frame may be handed in is the
/// runtime's to know and is not said. What tells is that the time of the frame after one that was too late is more than a frame on.
/// A runtime need not say so of every frame it missed.
pub struct Wait {
    /// None once it is given up.
    parts: Option<u32>,
    waited: bool,
    after_a_wait: Frames,
    after_none: Frames,
}

impl Wait {
    pub fn new() -> Wait {
        Wait { parts: Some(PARTS), waited: false, after_a_wait: Frames::default(), after_none: Frames::default() }
    }

    /// Where the headset's frame is `period` long.
    pub fn most(&self, period: Duration) -> Duration {
        self.parts.map_or(Duration::ZERO, |parts| period / parts)
    }

    /// The frame at hand waited for a picture, or did not.
    pub fn waited(&mut self, waited: bool) {
        self.waited = waited;
    }

    /// The frame after it is `step` nanoseconds later. Answers what to log where the wait is shortened for that.
    pub fn next(&mut self, step: i64, period: i64) -> Option<String> {
        let missed = step > period + period / 2;
        let frames = if self.waited { &mut self.after_a_wait } else { &mut self.after_none };
        frames.all += 1;
        frames.missed += u32::from(missed);
        let (after, none) = (&self.after_a_wait, &self.after_none);
        // A busy PC misses frames without any wait as well.
        if after.missed < MISSED_AT_MOST || (none.all != 0 && after.missed * none.all <= 2 * none.missed * after.all) {
            if after.all + none.all >= JUDGED_BY {
                // Older frames count for less, and are not forgotten: there may have been none without a wait since.
                for n in [&mut self.after_a_wait, &mut self.after_none] {
                    *n = Frames { all: n.all / 2, missed: n.missed / 2 };
                }
            }
            return None;
        }
        let missed = after.missed;
        (self.after_a_wait, self.after_none) = Default::default();
        let parts = self.parts?;
        self.parts = Some(parts * 2).filter(|parts| *parts <= PARTS_AT_MOST);
        Some(match self.parts {
            Some(parts) => format!("vr: the headset missed {missed} frames in which a picture of the game's was waited for; from now on that takes at most a {parts}th of a frame"),
            None => format!("vr: the headset missed {missed} frames in which a picture of the game's was waited for, and none is any more"),
        })
    }
}

/// A game's pictures while it kept up with the headset.
#[derive(Default)]
pub struct Tally {
    nanos: i64,
    frames: u64,
    made: u64,
    shown: u64,
    last: Option<u64>,
}

impl Tally {
    /// A frame of the headset's, `step` nanoseconds after the last: the game has made `made` pictures since it was started, and
    /// one of them is `new` in the headset.
    pub fn frame(&mut self, step: i64, made: u64, new: bool) {
        if let Some(last) = self.last.replace(made) {
            self.nanos += step;
            self.frames += 1;
            self.made += made.saturating_sub(last);
            self.shown += u64::from(new);
        }
    }

    /// None for a game that was there for less than a second.
    pub fn said(&self, pid: u32) -> Option<String> {
        let seconds = self.nanos as f64 / 1e9;
        let a_second = |n: u64| n as f64 / seconds;
        (seconds >= 1.0).then(|| format!("vr: process {pid} had {:.1} new pictures a second shown in the headset and made {:.1}, over {seconds:.0} s with {:.1} frames a second", a_second(self.shown), a_second(self.made), a_second(self.frames)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const PERIOD: i64 = 11_111_111;

    /// `frames` of which every `nth` is missed, all after a wait or all after none.
    fn go(wait: &mut Wait, waited: bool, frames: u32, nth: u32) -> Vec<String> {
        (1..=frames)
            .filter_map(|i| {
                wait.waited(waited);
                wait.next(if i % nth == 0 { 2 * PERIOD } else { PERIOD }, PERIOD)
            })
            .collect()
    }

    fn most(wait: &Wait) -> u128 {
        wait.most(Duration::from_nanos(PERIOD as u64)).as_micros()
    }

    #[test]
    fn the_wait_is_given_up_by_halves_where_frames_are_missed_for_it() {
        let mut wait = Wait::new();
        assert_eq!(most(&wait), 3703);
        for (left, says) in [(1851, "a 6th"), (925, "a 12th"), (0, "none is any more")] {
            go(&mut wait, false, 50, NEVER);
            let said = go(&mut wait, true, 50, 10);
            assert!(said.len() == 1 && said[0].contains(says), "{said:?}");
            assert_eq!(most(&wait), left);
        }
        assert!(go(&mut wait, true, 2000, 3).is_empty(), "there is nothing left to give up");
    }

    const NEVER: u32 = u32::MAX;

    #[test]
    fn the_wait_stays_where_frames_are_missed_as_often_without_it_or_seldom() {
        let mut wait = Wait::new();
        for _ in 0..20 {
            assert!(go(&mut wait, false, 100, 10).is_empty());
            assert!(go(&mut wait, true, 100, 10).is_empty());
        }
        let mut wait = Wait::new();
        assert!(go(&mut wait, true, 20_000, 250).is_empty());
        assert_eq!(most(&wait), 3703);
    }

    #[test]
    fn a_games_pictures_are_counted_as_made_and_as_shown() {
        let mut tally = Tally::default();
        assert_eq!(tally.said(7), None);
        // A repeat and one thrown away in every three frames.
        for i in 0..901u64 {
            tally.frame(PERIOD, 40 + i, i % 3 != 0);
        }
        assert_eq!(tally.said(7).unwrap(), "vr: process 7 had 60.0 new pictures a second shown in the headset and made 90.0, over 10 s with 90.0 frames a second");
    }
}
