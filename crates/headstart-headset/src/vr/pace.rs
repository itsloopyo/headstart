// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The game's pictures against the headset's frames: how long one is waited for, and how many were shown.

use std::time::{Duration, Instant};

/// How much of the headset's frame a picture that is not there yet is waited for: one part in this many. A game at the
/// headset's rate whose pictures take about a whole frame, or two, has them done close to the moment they are looked for.
/// Without the wait, one that comes just too late has the last shown twice, and is thrown away for the one after it. With it, one
/// that comes in this time is shown at once, and one that comes later is shown in the next frame, as are all after it until one is
/// early. So what a game wavers by, short of this, does not take it to and fro between the two.
const PARTS: u32 = 3;
/// How often a picture is looked for again meanwhile.
const LOOK_EVERY: Duration = Duration::from_micros(250);
/// This many frames missed after a wait, within so many that waited, and the wait is put on trial.
const MISSED_AT_MOST: u32 = 5;
const JUDGED_BY: u32 = 900;
/// A trial's two halves are each as long as it took to miss that many, and no shorter than this.
const TRIED_FOR: u32 = 90;
/// Fewer missed frames than this say nothing against the wait.
const MISSED_AT_LEAST: u32 = 3;
/// In nanoseconds: how long a trial's outcome stands. After each in a row that goes against the wait it is twice as long, up to the
/// longest.
const STANDS: i64 = 60_000_000_000;
const STANDS_AT_MOST: i64 = 10 * STANDS;

/// Looks for a picture until there is one or it is `until`. Answers whether there was none at the first look.
pub fn wait_for<E>(until: Instant, now: impl Fn() -> Instant, mut there: impl FnMut() -> Result<bool, E>, sleep: impl Fn(Duration)) -> Result<bool, E> {
    let to_come = !there()?;
    let mut still = to_come;
    while still && now() < until {
        sleep(LOOK_EVERY);
        still = !there()?;
    }
    Ok(to_come)
}

/// The time from one of the headset's frames to the next, both of which the runtime wanted a picture in.
#[derive(Default)]
pub struct Steps {
    last: Option<i64>,
}

impl Steps {
    /// None for a frame after a break in them, and in it.
    pub fn next(&mut self, now: i64, wanted: bool) -> Option<i64> {
        let last = std::mem::replace(&mut self.last, wanted.then_some(now));
        last.filter(|_| wanted).map(|last| now - last)
    }

    /// The session takes no frames for now.
    pub fn stop(&mut self) {
        self.last = None;
    }
}

#[derive(Default)]
struct Frames {
    all: u32,
    missed: u32,
}

enum Stage {
    Watched,
    /// For `each` frames that would have waited there is no wait, to see what is missed then.
    Off { each: u32 },
    /// And for as many there is again. What was missed before the trial may have been the game's loading.
    On { each: u32, missed_without: u32 },
    /// The trial is over, and its outcome stands for so many nanoseconds more.
    Settled { waits: bool, left: i64 },
}

/// The wait, which is given up for a while where the headset misses frames for it. How late a frame may be handed in is the
/// runtime's to know and is not said. What tells is that the time of the frame after one that was too late is more than a frame on.
/// A runtime need not say so of every frame it missed.
pub struct Wait {
    stage: Stage,
    seen: Frames,
    /// The last frame had no picture at the first look, and whether it waited for one.
    to_come: bool,
    waited: bool,
    stands: i64,
    /// From when HeadStart was let go on with a frame to when that is seen, in nanoseconds and all together, and of how many: after
    /// a frame that waited for a picture, and after one that did not. A runtime may let go later where the last frame took longer.
    ahead: [(i64, u32); 2],
}

impl Wait {
    pub fn new() -> Wait {
        Wait { stage: Stage::Watched, seen: Frames::default(), to_come: false, waited: false, stands: STANDS, ahead: [(0, 0); 2] }
    }

    /// Where the headset's frame is `period` long.
    pub fn most(&self, period: Duration) -> Duration {
        if self.waits() { period / PARTS } else { Duration::ZERO }
    }

    /// The frame at hand had no picture at the first look, or had one.
    pub fn looked(&mut self, to_come: bool) {
        self.waited = to_come && self.waits();
        self.to_come = to_come;
    }

    fn waits(&self) -> bool {
        !matches!(self.stage, Stage::Off { .. } | Stage::Settled { waits: false, .. })
    }

    /// The frame at hand is seen in so many nanoseconds.
    pub fn ahead(&mut self, nanos: i64) {
        let (sum, of) = &mut self.ahead[usize::from(!self.waited)];
        *sum += nanos;
        *of += 1;
    }

    /// The frame at hand comes `step` nanoseconds after the last. Answers what to log where that ends the wait for a while.
    pub fn next(&mut self, step: i64, period: i64) -> Option<String> {
        if let Stage::Settled { left, .. } = &mut self.stage {
            *left -= step;
            if *left <= 0 {
                self.stage = Stage::Watched;
            }
            return None;
        }
        // One that has its picture at once is the same with the wait and without.
        if !self.to_come {
            return None;
        }
        self.seen.all += 1;
        self.seen.missed += u32::from(step > period + period / 2);
        let Frames { all, missed } = self.seen;
        let stage = match &self.stage {
            Stage::Watched if missed >= MISSED_AT_MOST => Stage::Off { each: all.max(TRIED_FOR) },
            Stage::Watched if all >= JUDGED_BY => Stage::Watched,
            Stage::Off { each } if all >= *each => Stage::On { each: *each, missed_without: missed },
            Stage::On { each, missed_without } if all >= *each => {
                let waits = missed < MISSED_AT_LEAST || missed <= 2 * *missed_without;
                Stage::Settled { waits, left: if waits { STANDS } else { self.stands } }
            }
            _ => return None,
        };
        let said = match (&self.stage, &stage) {
            (_, Stage::Settled { waits: true, .. }) => {
                self.stands = STANDS;
                None
            }
            (Stage::On { missed_without, .. }, Stage::Settled { left, .. }) => {
                self.stands = (self.stands * 2).min(STANDS_AT_MOST);
                Some(format!("vr: the headset missed {missed} of {all} frames while a picture of the game's was waited for and {missed_without} of as many without, so none is for {} s", left / 1_000_000_000))
            }
            _ => None,
        };
        (self.stage, self.seen) = (stage, Frames::default());
        said
    }

    /// For the log. None where the runtime does not say what the time is.
    pub fn said(&self) -> Option<String> {
        let [after, none] = self.ahead.map(|(sum, of)| match of {
            0 => "not known".to_string(),
            of => format!("{:.1} ms ({of} frames)", sum as f64 / f64::from(of) / 1e6),
        });
        self.ahead.iter().any(|(_, of)| *of > 0).then(|| format!("vr: the runtime let go of a frame so long before it was seen: {after} after one that waited for a picture, {none} after one that did not"))
    }
}

/// A game's pictures against the headset's frames.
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

    /// The game is not in the headset for now, and what it makes meanwhile does not count.
    pub fn away(&mut self) {
        self.last = None;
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
    use std::cell::Cell;
    use std::collections::VecDeque;

    use super::*;

    const PERIOD: i64 = 11_111_111;
    const FRAME: Duration = Duration::from_nanos(PERIOD as u64);

    /// `frames` in which a picture is waited for whenever it may be, of which `misses` says which are missed: by their number, and
    /// by whether they waited.
    fn go(wait: &mut Wait, frames: u32, misses: impl Fn(u32, bool) -> bool) -> Vec<String> {
        (0..frames)
            .filter_map(|i| {
                let waited = waits(wait);
                wait.looked(true);
                wait.next(if misses(i, waited) { 2 * PERIOD } else { PERIOD }, PERIOD)
            })
            .collect()
    }

    fn waits(wait: &Wait) -> bool {
        !wait.most(FRAME).is_zero()
    }

    #[test]
    fn the_wait_is_given_up_for_a_while_where_frames_are_missed_for_it() {
        for nth in [1, 3, 20] {
            let mut wait = Wait::new();
            let missed = |i: u32, waited: bool| waited && i % nth == 0;
            let said = go(&mut wait, 1000, missed);
            assert!(said.len() == 1 && said[0].contains("and 0 of as many without, so none is for 60 s"), "{said:?}");
            assert!(!waits(&wait));
            // It is tried again after that, and for longer each time then.
            let said = go(&mut wait, 7000, missed);
            assert!(said.len() == 1 && said[0].contains("for 120 s"), "{said:?}");
            let said = go(&mut wait, 200_000, missed);
            assert!(said[0].contains("for 240 s") && said[1].contains("for 480 s") && said[2..].iter().all(|s| s.contains("for 600 s")), "{said:?}");
            // A trial that goes for the wait has the next that does not start from a minute.
            while !waits(&wait) {
                go(&mut wait, 1, missed);
            }
            assert!(go(&mut wait, 5, |_, _| true).is_empty());
            assert!(go(&mut wait, 8000, |_, _| false).is_empty());
            let said = go(&mut wait, 2500, missed);
            assert!(said.len() == 1 && said[0].contains("for 60 s"), "{said:?}");
        }
    }

    #[test]
    fn two_missed_frames_do_not_lose_a_trial_and_three_do() {
        for (missed, stays) in [(2, true), (3, false)] {
            let mut wait = Wait::new();
            go(&mut wait, 5, |_, _| true);
            go(&mut wait, 90, |_, _| false);
            assert!(waits(&wait), "the second half");
            assert_eq!(go(&mut wait, 90, |i, _| i < missed).is_empty(), stays);
            assert_eq!(waits(&wait), stays);
        }
    }

    /// A game that stops as the wait is put back says nothing of it, however many frames go by.
    #[test]
    fn a_trial_goes_on_only_in_frames_that_have_a_picture_to_come() {
        let idle = |wait: &mut Wait| {
            for _ in 0..2000 {
                wait.looked(false);
                assert_eq!(wait.next(PERIOD, PERIOD), None);
            }
        };
        let mut wait = Wait::new();
        go(&mut wait, 5, |_, _| true);
        idle(&mut wait);
        assert!(!waits(&wait), "nor does the first half end");
        go(&mut wait, 90, |_, _| false);
        idle(&mut wait);
        let said = go(&mut wait, 90, |i, _| i % 10 == 0);
        assert!(said.len() == 1 && said[0].contains("missed 9 of 90"), "{said:?}");
    }

    #[test]
    fn no_step_goes_over_a_break() {
        let mut steps = Steps::default();
        let mut next = |now, wanted| steps.next(now, wanted);
        assert_eq!([next(10, true), next(21, true), next(43, true)], [None, Some(11), Some(22)]);
        // The runtime wants none in two, and then does again.
        assert_eq!([next(54, false), next(65, false), next(76, true), next(87, true)], [None, None, None, Some(11)]);
        // The session is stopped, and begun again long after.
        steps.stop();
        assert_eq!([steps.next(9000, true), steps.next(9011, true)], [None, Some(11)]);
    }

    /// In a game that is waited for in every frame there is nothing else to compare with.
    #[test]
    fn the_wait_is_back_after_a_burst_of_missed_frames() {
        for burst in [15, 60, 300] {
            let mut wait = Wait::new();
            assert!(go(&mut wait, 500, |_, _| false).is_empty());
            assert!(go(&mut wait, burst, |_, _| true).is_empty());
            assert!(go(&mut wait, 1500, |_, _| false).is_empty());
            assert!(waits(&wait), "after {burst}");
        }
    }

    #[test]
    fn the_wait_stays_where_frames_are_missed_as_often_without_it_or_seldom() {
        // Each of a runtime's frames is two long, at half the rate it says. Then a busy PC, and one that is not.
        for nth in [1, 10, 250] {
            let mut wait = Wait::new();
            assert!(go(&mut wait, 20_000, |i, _| i % nth == 0).is_empty());
            let on = (0..5400).filter(|i| go(&mut wait, 1, |_, _| i % nth == 0).is_empty() && waits(&wait)).count();
            assert!(on > 5000, "it is off for no longer than a trial takes: {on}");
        }
    }

    #[test]
    fn what_the_runtime_leaves_of_a_frame_is_said_with_the_wait_and_without() {
        let mut wait = Wait::new();
        assert_eq!(wait.said(), None);
        for (waited, nanos) in [(true, 20_000_000), (false, 24_000_000), (true, 21_000_000)] {
            wait.looked(waited);
            wait.ahead(nanos);
        }
        assert_eq!(wait.said().unwrap(), "vr: the runtime let go of a frame so long before it was seen: 20.5 ms (2 frames) after one that waited for a picture, 24.0 ms (1 frames) after one that did not");
    }

    /// How many of 1000 of the headset's frames have a new picture of a game that makes one for each, done `takes` milliseconds
    /// after it was told where the head is, give or take half of `wavers`. By a clock of its own, on which nothing is ever late.
    fn new_ones_shown(wait: &Wait, takes: f64, wavers: f64) -> usize {
        let start = Instant::now();
        let ms = |ms: f64| Duration::from_secs_f64(ms / 1000.0);
        let (clock, mut on_the_way, mut newest, mut shown, mut new) = (Cell::new(start), VecDeque::new(), 0, 0, 0);
        for i in 1..=1010u32 {
            let at = start + FRAME * i;
            clock.set(at);
            // Spread evenly, and never twice alike.
            on_the_way.push_back((at + ms(takes + wavers * ((f64::from(i) * 0.618_034).fract() - 0.5)), i));
            let there = || {
                while on_the_way.front().is_some_and(|(done, _)| *done <= clock.get()) {
                    newest = on_the_way.pop_front().unwrap().1;
                }
                Ok::<bool, ()>(newest != shown)
            };
            wait_for(at + wait.most(FRAME), || clock.get(), there, |time| clock.set(clock.get() + time)).unwrap();
            // The first few are from before the game keeps time.
            new += usize::from(newest != shown && i > 10);
            shown = newest;
        }
        new
    }

    /// At 90 Hz, where a frame is 11.1 ms. One look a frame shows fewer of those that are done about when it comes.
    #[test]
    fn a_game_at_the_headsets_rate_has_each_picture_shown_once_whenever_it_is_done() {
        let (on, off) = (Wait::new(), Wait { stage: Stage::Settled { waits: false, left: 1 }, ..Wait::new() });
        for tenths in 50..250 {
            let takes = f64::from(tenths) / 10.0;
            for wavers in [0.5, 1.5, 3.0] {
                let shown = new_ones_shown(&on, takes, wavers);
                assert!(shown >= 998, "{shown} of 1000, with pictures that take {takes} ms and waver by {wavers}");
            }
        }
        for takes in [11.1, 22.2] {
            assert!(new_ones_shown(&off, takes, 3.0) < 700);
        }
    }

    #[test]
    fn ten_pictures_a_second_on_a_hundred_hz_headset() {
        let mut tally = Tally::default();
        for frame in 0..=300 {
            tally.frame(10_000_000, 1 + frame / 10, frame % 10 == 0);
        }
        assert_eq!(tally.said(7).unwrap(), "vr: process 7 had 10.0 new pictures a second shown in the headset and made 10.0, over 3 s with 100.0 frames a second");
    }

    #[test]
    fn a_games_pictures_are_counted_as_made_and_as_shown() {
        let mut tally = Tally::default();
        assert_eq!(tally.said(7), None);
        // A repeat and one thrown away in every three frames.
        for i in 0..901u64 {
            tally.frame(PERIOD, 40 + i, i % 3 != 0);
        }
        let said = "vr: process 7 had 60.0 new pictures a second shown in the headset and made 90.0, over 10 s with 90.0 frames a second";
        assert_eq!(tally.said(7).unwrap(), said);
        // What it makes while it is not in the headset is no picture that could have been.
        tally.away();
        tally.frame(PERIOD, 5000, true);
        assert_eq!(tally.said(7).unwrap(), said);
    }
}
