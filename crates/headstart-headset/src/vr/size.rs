// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! How large a game is asked to draw each eye.

/// How large that is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Resolution {
    /// Of the width and the height the headset asks for, from [`LEAST`] to [`FULL`].
    Percent(u32),
    /// As large as the game has a new picture for each of the headset's frames at.
    Automatic,
}

pub const LEAST: u32 = 50;
pub const FULL: u32 = 100;

/// An engine's own pictures of a frame are in steps of this many pixels.
pub const PIXELS: u32 = 8;

/// `percent` of `full`. All of it is what the headset asks for, to the pixel.
pub fn part_of(full: (u32, u32), percent: u32) -> (u32, u32) {
    let part = |of: u32| ((of * percent + 50 * PIXELS) / (100 * PIXELS) * PIXELS).clamp(PIXELS, of.max(PIXELS));
    if percent >= FULL { full } else { (part(full.0), part(full.1)) }
}

const SECOND: i64 = 1_000_000_000;

/// How long the headset's frames are at its own rate. A runtime may have a game that is late draw every second or third of them
/// only, and says then that they are longer.
#[derive(Default)]
pub struct Goal {
    fastest: Option<i64>,
    /// The length the frames have now, and for how long they have had it.
    now: (i64, i64),
}

impl Goal {
    /// One as short as this is taken at its word after so long.
    const FASTER: i64 = SECOND;
    /// The player has set the headset to a lower rate. One that is a half or a third of the last cannot be told from a runtime
    /// that has the game draw less often.
    const SLOWER: i64 = 60 * SECOND;

    /// A frame `period` long. `told` is the headset's rate where the runtime says it. Answers how long one is at that.
    pub fn next(&mut self, period: i64, told: Option<f32>) -> Option<i64> {
        if let Some(rate) = told.filter(|r| r.is_finite() && *r >= 20.0) {
            return Some((SECOND as f64 / f64::from(rate)) as i64);
        }
        if period <= 0 {
            return self.fastest;
        }
        let near = |a: i64, b: i64| (a - b).abs() * 50 < b;
        self.now = if near(period, self.now.0) { (self.now.0, self.now.1 + period) } else { (period, period) };
        let (now, since) = self.now;
        let anew = match self.fastest {
            None => true,
            Some(f) if near(now, f) => false,
            Some(f) if now < f => since >= Self::FASTER,
            Some(f) => since >= Self::SLOWER && !(2..=4).any(|n| near(now, n * f)),
        };
        if anew {
            self.fastest = Some(now);
        }
        self.fastest
    }
}

/// The sizes Automatic goes between. It stops where the picture is still sharp: at 70% and 60% RoadCraft looked very low in
/// resolution, and 60% had next to no more pictures than 70%. A player who wants less than the last sets it by hand.
const STEPS: [u32; 3] = [100, 90, 80];
/// What is judged at a time, and how many of the card's readings are in it. The first is partly of the time before.
const JUDGED: i64 = 3 * SECOND;
const READINGS: usize = 2;
/// A game that has nothing new for so long hitches, which is no part of its pace.
const HITCHES: i64 = SECOND / 4;
/// It loads or saves.
const LOADS: i64 = SECOND;
/// The engine makes its pictures anew after a change, and its histories fill again. With what is judged after it, two changes are
/// ten seconds apart at the least.
const SETTLES: i64 = 7 * SECOND;
/// An engine may be slow to give back what it drew into before a change, so there are only so many of them: about `MANY` at first (a
/// trial that has begun goes through to its end), and one more for each `ONE_MORE` that has gone by.
const MANY: i64 = 12;
const ONE_MORE: i64 = 600 * SECOND;
/// How long a runtime that has the game draw every second frame only is given to see that it is fast enough now.
const NOTICES: i64 = 12 * SECOND;
/// The share of the headset's frames with a new picture that is as good as all.
const KEEPS: f64 = 0.95;
/// A game that keeps the card this busy is held up by it. The headset's own software has the rest.
const FULL_CARD: f64 = 0.85;
/// A smaller picture has helped where the game shows this many times as many, and not where it is no more.
const HELPS: f64 = 1.04;
/// The next larger size is tried once the card would be no busier than this at it.
const ROOM: f64 = 0.85;
/// How long it has to have that room, and how long a size that did not help is not tried again. Each is twice as long after
/// each time in a row it came to nothing.
const CALM: i64 = 20 * SECOND;
const RESTS: i64 = 60 * SECOND;
const AT_MOST: i64 = 600 * SECOND;
/// A smaller size that is given up so soon, with the game still behind, had not helped after all: its pace went up by itself.
const PROVES: i64 = 180 * SECOND;
/// A size on trial is taken back where the card has not been read for so long.
const UNREAD: i64 = 10 * SECOND;
/// So many times in a row a smaller picture has to come to nothing at a picture for every second of the headset's frames, or
/// third, for that to be the rate the player has set.
const IN_VAIN: u32 = 3;

/// One of the headset's frames in which the player was inside the game.
#[derive(Clone, Copy)]
pub struct Frame {
    /// Since the last one, in nanoseconds.
    pub step: i64,
    /// How long one is at the headset's own rate, and whether the runtime says so.
    pub goal: i64,
    pub told: bool,
    /// It has a new picture of the game's.
    pub new: bool,
    /// How often the card's load has been read, and what the last reading was.
    pub card: (u64, Option<f64>),
}

#[derive(Clone, Copy, PartialEq, Debug)]
struct Seen {
    /// New pictures for each of the headset's frames at its own rate.
    pace: f64,
    /// The share of the time that the game, and HeadStart for its pictures, had the card at work.
    card: f64,
}

impl Seen {
    /// How busy the card would be with a picture for each frame, where more than 1 cannot be.
    fn needs(&self) -> f64 {
        self.card / self.pace.max(0.01)
    }

    /// The game has a picture for every second frame, or third, as where it waits for the headset with each one and just misses.
    fn skips(&self) -> bool {
        (2..=4).any(|n| (self.pace * f64::from(n) - 1.0).abs() < 0.08)
    }

    fn keeps_up(&self) -> bool {
        self.pace >= KEEPS
    }

    /// The card is what keeps it from more.
    fn held_by_card(&self) -> bool {
        !self.keeps_up() && (self.card >= FULL_CARD || (self.skips() && self.needs() > 1.0))
    }
}

#[derive(Default)]
struct Window {
    nanos: i64,
    goal: i64,
    new: u32,
    /// How long there has been nothing new, and for how many frames.
    since_new: i64,
    stale: i64,
    read: Option<u64>,
    /// There was a hitch in the time the next reading is of.
    hitched: bool,
    /// The headset's frames in `nanos`.
    frames: i64,
    cards: Vec<f64>,
}

enum Trial {
    /// It was made smaller, from the step `from` at first, where it was `before`. For `left` more a picture for
    /// every second frame is no sign yet that it came to nothing.
    Smaller { from: usize, before: Seen, left: i64 },
    /// It was made larger, where it was `before`, and is watched for so many nanoseconds more.
    Larger { left: i64, before: Seen },
}

/// The size of one game's pictures, which goes by whether it keeps up with the headset and whether the card is why not.
pub struct Automatic {
    at: usize,
    settles: i64,
    window: Window,
    /// The last window, where the game did not keep up in it.
    held: Option<Seen>,
    trial: Option<Trial>,
    /// Goes up by `ONE_MORE` with each change, and down with the time.
    spent: i64,
    /// How long the card has to have room before a larger size is tried.
    calms: i64,
    /// How long no smaller size is tried, and how long that will be the next time.
    rest: i64,
    rests: i64,
    /// How long the card has had room for the next larger size.
    roomy: i64,
    /// How long ago it was last made smaller, until that has come to something or nothing.
    smaller: Option<i64>,
    /// How often the card has been read, and how long it has not been.
    reads: u64,
    unread: i64,
    /// How long the last window was.
    watched: i64,
    /// How many of the headset's frames at its own rate the runtime made one of in it.
    each: i64,
    /// As many are taken for one, once it has kept to that whatever the size.
    slower: i64,
    in_vain: u32,
    /// The runtime says what the headset's rate is, so that no other is guessed.
    told: bool,
    /// How long that is held to: a game the card holds up has its rate back only after it is made smaller. And for how long the
    /// next time.
    lapse: i64,
    lapses: i64,
}

impl Default for Automatic {
    fn default() -> Automatic {
        Automatic { at: 0, settles: 0, window: Window::default(), held: None, trial: None, spent: 0, calms: CALM, rest: 0, rests: RESTS, roomy: 0, smaller: None, reads: 0, unread: 0, watched: 0, each: 1, slower: 1, in_vain: 0, told: false, lapse: 0, lapses: AT_MOST }
    }
}

impl Automatic {
    pub fn percent(&self) -> u32 {
        STEPS[self.at]
    }

    /// Not a frame of play: the picture is flat, stands still or is not wanted. What was seen up to it says nothing.
    pub fn away(&mut self) {
        (self.window, self.held) = (Window::default(), None);
    }

    /// Answers why the size is another from here on, where it is.
    pub fn next(&mut self, frame: Frame) -> Option<String> {
        self.rest = (self.rest - frame.step).max(0);
        self.told = frame.told;
        self.spent = (self.spent - frame.step).max(0);
        if self.slower > 1 {
            self.lapse -= frame.step;
            if self.lapse <= 0 {
                self.slower = 1;
            }
        }
        self.smaller = self.smaller.map(|ago| ago + frame.step);
        if self.smaller.is_some_and(|ago| ago >= PROVES) {
            (self.smaller, self.rests) = (None, RESTS);
        }
        if self.settles > 0 {
            self.settles -= frame.step;
            return None;
        }
        let (reads, card) = frame.card;
        self.unread = if reads != self.reads && card.is_some() { 0 } else { self.unread + frame.step };
        self.reads = reads;
        if self.unread >= UNREAD {
            let back = match self.trial.take() {
                Some(Trial::Smaller { from, .. }) => Some(from),
                Some(Trial::Larger { .. }) => Some(self.at + 1),
                None => None,
            };
            return back.map(|to| self.go(to, "how busy the graphics card is can no longer be read"));
        }
        let seen = self.watch(frame)?;
        self.judge(seen)
    }

    fn watch(&mut self, f: Frame) -> Option<Seen> {
        let goal = f.goal * self.slower;
        let w = &mut self.window;
        if w.goal != goal {
            *w = Window { goal, ..Window::default() };
        }
        w.since_new += f.step;
        w.nanos += f.step;
        w.frames += 1;
        if w.since_new > LOADS {
            self.away();
            return None;
        }
        if w.since_new > HITCHES {
            // Of a longer one, what is up to here has been taken out.
            let (nanos, frames) = if w.since_new - f.step > HITCHES { (f.step, 1) } else { (w.since_new, w.stale + 1) };
            (w.nanos, w.frames, w.hitched) = (w.nanos - nanos, w.frames - frames, true);
        }
        if f.new {
            w.new += u32::from(w.since_new <= HITCHES);
            (w.since_new, w.stale) = (0, 0);
        } else {
            w.stale += 1;
        }
        // The first reading that comes is of the time before as well.
        match w.read {
            None => w.read = Some(f.card.0 + 1),
            Some(read) if f.card.0 > read => {
                w.read = Some(f.card.0);
                if !std::mem::take(&mut w.hitched) {
                    w.cards.extend(f.card.1);
                }
            }
            _ => {}
        }
        if w.nanos < JUDGED || w.cards.len() < READINGS || w.since_new > HITCHES {
            return None;
        }
        // What may become a hitch goes with the window it ends in.
        (w.nanos, w.frames) = (w.nanos - w.since_new, w.frames - w.stale);
        let next = Window { goal, nanos: w.since_new, frames: w.stale, since_new: w.since_new, stale: w.stale, ..Window::default() };
        let w = std::mem::replace(w, next);
        let pace = (f64::from(w.new) * w.goal as f64 / w.nanos as f64).min(1.0);
        if let Some(Trial::Larger { left, .. } | Trial::Smaller { left, .. }) = &mut self.trial {
            *left -= w.nanos;
        }
        (self.watched, self.each) = (w.nanos, ((w.nanos / w.frames.max(1) + f.goal / 2) / f.goal).max(1));
        if self.each < self.slower {
            // The runtime has gone back to more of them.
            (self.slower, self.in_vain, self.lapses) = (1, 0, AT_MOST);
            return None;
        }
        Some(Seen { pace, card: w.cards.iter().sum::<f64>() / w.cards.len() as f64 })
    }

    fn judge(&mut self, seen: Seen) -> Option<String> {
        let before_last = std::mem::replace(&mut self.held, (!seen.keeps_up()).then_some(seen));
        match self.trial {
            Some(Trial::Smaller { from, before, left }) => {
                if seen.keeps_up() || seen.pace >= before.pace * HELPS {
                    (self.trial, self.smaller, self.in_vain) = (None, Some(0), 0);
                    return None;
                }
                if before.skips() && seen.needs() > KEEPS && self.at + 1 < STEPS.len() {
                    self.trial = Some(Trial::Smaller { from, before, left: NOTICES });
                    return Some(self.go_as_seen(self.at + 1, seen, "it still has a picture for every second frame or third only"));
                }
                if before.skips() && left > 0 {
                    return None;
                }
                self.trial = None;
                self.rests();
                self.in_vain = if self.each > self.slower && !self.told { self.in_vain + 1 } else { 0 };
                if self.in_vain >= IN_VAIN {
                    // Once more in vain is enough the next time.
                    (self.slower, self.in_vain) = (self.each, IN_VAIN - 1);
                    (self.lapse, self.lapses) = (self.lapses, self.lapses.saturating_mul(2));
                }
                Some(self.go_as_seen(from, seen, "smaller ones did not help"))
            }
            Some(Trial::Larger { before, .. }) if !seen.keeps_up() && (before.keeps_up() || (seen.pace * HELPS <= before.pace && seen.held_by_card())) => {
                self.trial = None;
                self.calms = (self.calms * 2).min(AT_MOST);
                Some(self.go_as_seen(self.at + 1, seen, "it does not keep up with larger ones"))
            }
            Some(Trial::Larger { left, .. }) => {
                if left <= 0 {
                    (self.trial, self.calms) = (None, (self.calms / 2).max(CALM));
                }
                None
            }
            // A size on trial may have to be taken back.
            None if self.spent > (MANY - 2) * ONE_MORE => None,
            None => {
                // Also where it is behind and the card is no longer why: small pictures would then be for nothing.
                let larger = self.at.checked_sub(1).filter(|&to| seen.card * self.pixels_from(to) <= ROOM);
                self.roomy = if larger.is_some() { self.roomy + self.watched } else { 0 };
                if let Some(larger) = larger.filter(|_| self.roomy >= self.calms) {
                    self.trial = Some(Trial::Larger { left: RESTS, before: seen });
                    if self.smaller.take().is_some() && !seen.keeps_up() {
                        self.rests();
                    }
                    return Some(self.go_as_seen(larger, seen, "the graphics card has room for larger ones"));
                }
                if seen.keeps_up() {
                    return None;
                }
                // Twice in a row, so that a moment does not count.
                let last = before_last.filter(|_| self.rest == 0 && self.at + 1 < STEPS.len())?;
                let before = Seen { pace: (last.pace + seen.pace) / 2.0, card: (last.card + seen.card) / 2.0 };
                if !(last.held_by_card() && seen.held_by_card() && before.held_by_card()) {
                    return None;
                }
                // The largest that could be enough, if all of the card's work shrank with the picture.
                let to = (self.at + 1..STEPS.len()).find(|&to| before.needs() * self.pixels_from(to) <= KEEPS).unwrap_or(STEPS.len() - 1);
                self.trial = Some(Trial::Smaller { from: self.at, before, left: NOTICES });
                Some(self.go_as_seen(to, before, "the graphics card holds the game up"))
            }
        }
    }

    /// No smaller size is tried for a while, and for longer the next time.
    fn rests(&mut self) {
        (self.rest, self.rests) = (self.rests, (self.rests * 2).min(AT_MOST));
    }

    /// How many times as many pixels a picture has at the step `to`.
    fn pixels_from(&self, to: usize) -> f64 {
        (f64::from(STEPS[to]) / f64::from(STEPS[self.at])).powi(2)
    }

    fn go_as_seen(&mut self, to: usize, seen: Seen, why: &str) -> String {
        let why = format!("{why} ({:.0}% of the headset's frames had a new picture, and the graphics card was {:.0}% busy with it at {}% of the size)", seen.pace * 100.0, seen.card * 100.0, STEPS[self.at]);
        self.go(to, &why)
    }

    fn go(&mut self, to: usize, why: &str) -> String {
        (self.at, self.settles) = (to, SETTLES);
        self.spent += ONE_MORE;
        (self.roomy, self.unread) = (0, 0);
        self.away();
        why.into()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const PERIOD: i64 = 11_111_111;

    #[test]
    fn a_part_of_the_size_is_in_steps_an_engine_draws_and_all_of_it_is_as_the_headset_asks() {
        assert_eq!(part_of((2065, 2209), 100), (2065, 2209));
        assert_eq!(part_of((2064, 2208), 80), (1648, 1768));
        assert_eq!(part_of((2064, 2208), 50), (1032, 1104));
        assert_eq!(part_of((16, 12), 50), (8, 8));
    }

    /// A game, its card's milliseconds and all else that sets its pace.
    #[derive(Clone, Copy)]
    struct Game {
        /// What the card needs whatever the size, and for the pixels at all of it.
        always: f64,
        pixels: f64,
        processor: f64,
        /// The most pictures a second it makes.
        cap: f64,
        /// It draws from each of the headset's frames in turn and waits for the next one after that.
        waits: bool,
    }

    const GAME: Game = Game { always: 2.0, pixels: 4.0, processor: 5.0, cap: 1000.0, waits: false };
    /// RoboCop as it was measured at 100, 80 and 67%: 54.8, 68.5 and 81.7 a second.
    const HEAVY: Game = Game { always: 8.2, pixels: 10.0, ..GAME };

    struct Played {
        size: Automatic,
        said: Vec<String>,
        /// Every size, and the second it came at.
        sizes: Vec<(f64, u32)>,
        at: f64,
        due: f64,
        read: u64,
        goal: i64,
    }

    impl Played {
        fn new() -> Played {
            Played { size: Automatic::default(), said: Vec::new(), sizes: vec![(0.0, 100)], at: 0.0, due: 0.0, read: 0, goal: PERIOD }
        }

        /// The headset shows every `each`th frame only, as a runtime does that halves the rate.
        fn halved(&mut self, game: Game, seconds: f64, each: i64) -> &mut Played {
            let end = self.at + seconds;
            while self.at < end {
                let part = f64::from(self.size.percent()) / 100.0;
                let card = game.always + game.pixels * part * part;
                let goal = self.goal as f64 / 1e6;
                let step = goal * each as f64;
                let mut takes = card.max(game.processor).max(1000.0 / game.cap);
                if game.waits {
                    takes = (takes / step).ceil() * step;
                }
                let takes = takes.max(step);
                self.due += step / takes;
                let new = self.due >= 1.0 - 1e-9;
                self.due -= f64::from(u8::from(new));
                self.at += step / 1000.0;
                self.read = self.at as u64;
                let frame = Frame { step: self.goal * each, goal: self.goal, told: false, new, card: (self.read, Some((card / takes).min(1.0) * 0.97)) };
                if let Some(why) = self.size.next(frame) {
                    self.said.push(why);
                    self.sizes.push((self.at, self.size.percent()));
                }
            }
            self
        }

        fn play(&mut self, game: Game, seconds: f64) -> &mut Played {
            self.halved(game, seconds, 1)
        }

        fn percents(&self) -> Vec<u32> {
            self.sizes.iter().map(|(_, p)| *p).collect()
        }
    }

    #[test]
    fn a_game_the_card_holds_up_is_made_smaller_within_seconds_and_stays_so() {
        let mut p = Played::new();
        p.play(HEAVY, 1800.0);
        assert!(p.sizes[1].0 < 12.0, "{:?}", p.sizes);
        assert_eq!(p.percents(), [100, 80], "{:?}", p.said);
        // As large as it can be, and no smaller.
        let mut p = Played::new();
        p.play(Game { always: 3.0, pixels: 9.5, ..GAME }, 1800.0);
        assert_eq!(p.percents(), [100, 90], "{:?}", p.said);
    }

    #[test]
    fn however_heavy_a_game_is_it_is_never_drawn_under_80_percent() {
        for (waits, each) in [(false, 1), (true, 1), (false, 2)] {
            for card in (12..=60).step_by(4) {
                let mut p = Played::new();
                p.halved(Game { waits, ..HEAVY }.at_card(f64::from(card)), 1800.0, each);
                assert!(p.percents().iter().all(|s| *s >= 80), "{waits} {each} {card}: {:?} {:?}", p.sizes, p.said);
            }
        }
    }

    #[test]
    fn a_game_that_keeps_up_keeps_its_size() {
        assert_eq!(Played::new().play(GAME, 1800.0).percents(), [100]);
        assert_eq!(Played::new().play(Game { always: 4.0, pixels: 6.8, ..GAME }, 1800.0).percents(), [100]);
    }

    #[test]
    fn a_game_the_processor_holds_up_keeps_its_size() {
        for waits in [false, true] {
            assert_eq!(Played::new().play(Game { processor: 16.0, waits, ..HEAVY }.at_card(9.0), 7200.0).percents(), [100]);
        }
    }

    #[test]
    fn a_cap_of_the_games_own_keeps_the_size() {
        for cap in [30.0, 45.0, 60.0] {
            assert_eq!(Played::new().play(Game { cap, ..GAME }, 1800.0).percents(), [100], "{cap}");
        }
        assert_eq!(Played::new().play(Game { cap: 60.0, ..GAME }.at_card(12.0), 1800.0).percents(), [100]);
    }

    /// No two moments of a game are alike: what the card and the processor need is up to `by` more or less in each `every` seconds.
    fn uneven(mut p: Played, game: Game, by: f64, every: f64, seconds: f64, seed: u64) -> Played {
        let mut state = seed;
        while p.at < seconds {
            let mut times = || {
                // xorshift, for the same numbers in every run.
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                1.0 + by * (2.0 * (state >> 11) as f64 / (1u64 << 53) as f64 - 1.0)
            };
            let (card, processor) = (times(), times());
            p.play(Game { always: game.always * card, pixels: game.pixels * card, processor: game.processor * processor, ..game }, every);
        }
        p
    }

    const UNEVEN: [(f64, f64); 9] = [(0.03, 1.0), (0.03, 5.0), (0.03, 20.0), (0.1, 1.0), (0.1, 5.0), (0.1, 20.0), (0.2, 1.0), (0.2, 5.0), (0.2, 20.0)];

    #[test]
    fn an_uneven_game_that_the_processor_holds_up_keeps_its_size() {
        for (by, every) in UNEVEN {
            for seed in 1..=10 {
                let p = uneven(Played::new(), Game { processor: 16.0, ..HEAVY }.at_card(8.0), by, every, 3600.0, seed * 7919);
                assert_eq!(p.percents(), [100], "{by} {every} {seed}: {:?}", p.said);
            }
        }
    }

    #[test]
    fn an_uneven_game_that_the_card_holds_up_does_not_swing() {
        for (name, game) in [("heavy", HEAVY), ("just", HEAVY.at_card(13.0)), ("both", Game { processor: 15.0, ..HEAVY }.at_card(15.0))] {
            for (by, every) in UNEVEN {
                for seed in 1..=10 {
                    let p = uneven(Played::new(), game, by, every, 3600.0, seed * 7919);
                    // Where both hold it up as much, only trying shows which.
                    let most = if name == "both" { 19 } else { 13 };
                    assert!(p.sizes.len() <= most, "{name} {by} {every} {seed}: {:?} {:?}", p.sizes, p.said);
                }
            }
        }
    }

    #[test]
    fn a_hitch_every_few_seconds_does_not_keep_it_from_judging() {
        for every in [2.5, 4.0, 5.0, 6.0, 8.0] {
            let (mut size, mut at, mut due, mut hitch) = (Automatic::default(), 0.0, 0.0, 0.0);
            while at < 120.0 {
                let part = f64::from(size.percent()) / 100.0;
                due += 11.111 / (8.2 + 10.0 * part * part).max(11.111);
                at += 0.011_111;
                hitch = if at - hitch > every { at } else { hitch };
                let still = hitch > 0.0 && at - hitch < 0.4;
                let new = due >= 1.0 - 1e-9 && !still;
                due = if due >= 1.0 - 1e-9 { due - 1.0 } else { due };
                size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new, card: (at as u64, Some(if still { 0.5 } else { 0.96 })) });
            }
            assert_eq!(size.percent(), 80, "{every}: {}", size.percent());
        }
    }

    #[test]
    fn a_size_on_trial_is_taken_back_once_the_card_is_not_read_any_more() {
        let mut p = Played::new();
        p.play(HEAVY.at_card(26.0), 8.0);
        assert!(p.size.percent() < 100 && p.size.trial.is_some(), "{:?}", p.said);
        for i in 0..90 * 20 {
            p.size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new: i % 3 == 0, card: (p.read, Some(0.9)) });
        }
        assert_eq!(p.size.percent(), 100);
        // One that is known to help stays.
        let mut p = Played::new();
        p.play(HEAVY, 60.0);
        assert!((0..90 * 60).all(|_| p.size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new: true, card: (p.read, None) }).is_none()));
        assert_eq!(p.size.percent(), 80);
    }

    /// 120 to 60 Hz, which looks as a runtime does that halves the rate, with a game that keeps up at that.
    #[test]
    fn a_headset_set_to_half_its_rate_is_taken_for_that_after_a_few_tries_until_it_is_faster_again() {
        let mut p = Played { goal: 8_333_333, ..Played::new() };
        let game = Game { always: 4.0, pixels: 6.0, ..GAME };
        p.halved(game, 3600.0, 2);
        assert!(p.sizes.len() <= 16 && p.sizes[10].0 > 800.0 && p.size.percent() == 100, "{:?} {:?}", p.sizes, p.said);
        p.play(game, 60.0);
        assert!(p.size.percent() < 100, "{:?}", p.sizes);
    }

    #[test]
    fn a_game_that_the_processor_holds_up_after_the_card_did_has_its_size_back() {
        let mut p = Played::new();
        p.play(HEAVY, 120.0);
        assert_eq!(p.size.percent(), 80);
        p.play(Game { processor: 16.0, ..GAME }, 600.0);
        assert_eq!(p.size.percent(), 100, "{:?} {:?}", p.sizes, p.said);
    }

    /// The card is full by a hair, and the processor holds the game just as much: seen only by trying.
    #[test]
    fn a_size_that_does_not_help_is_taken_back_and_tried_ever_more_seldom() {
        let mut p = Played::new();
        p.play(Game { processor: 16.0, ..GAME }.at_card(15.5), 7200.0);
        let sizes = &p.sizes;
        assert!(sizes.iter().skip(1).step_by(2).all(|(_, s)| *s < 100) && sizes.iter().step_by(2).all(|(_, s)| *s == 100), "{sizes:?}");
        let tries: Vec<f64> = sizes.iter().skip(1).step_by(2).map(|(at, _)| *at).collect();
        let gaps: Vec<f64> = tries.windows(2).map(|t| t[1] - t[0]).collect();
        assert!(gaps[0] > 60.0 && gaps[1] > 120.0 && gaps[2] > 240.0 && gaps[3] > 480.0 && gaps[4..].iter().all(|g| *g > 600.0), "{gaps:?}");
        // It is small for seconds of all that.
        let small: f64 = sizes[1..].chunks(2).filter(|c| c.len() == 2).map(|c| c[1].0 - c[0].0).sum();
        assert!(small < 0.02 * 7200.0, "{small}");
    }

    #[test]
    fn a_runtime_that_halves_its_rate_is_no_slower_headset() {
        // The card needs 14 ms at all of the size, and the runtime has the game draw every second frame.
        let mut p = Played::new();
        p.halved(Game { always: 3.0, pixels: 11.0, ..GAME }, 12.0, 2);
        assert_eq!(p.size.percent(), 80, "{:?}", p.said);
        // Which has the runtime go back to every frame.
        p.play(Game { always: 3.0, pixels: 11.0, ..GAME }, 1800.0);
        assert_eq!(p.percents(), [100, 80], "{:?}", p.said);
        // One that stays at half though the card has long had time enough is not the card's.
        let mut p = Played::new();
        p.halved(Game { always: 3.0, pixels: 11.0, ..GAME }, 55.0, 2);
        assert_eq!(p.size.percent(), 100, "{:?}", p.said);
    }

    #[test]
    fn a_game_that_waits_for_the_headset_and_just_misses_every_second_frame_is_made_smaller() {
        let mut p = Played::new();
        p.play(Game { waits: true, ..HEAVY }.at_card(13.0), 600.0);
        assert_eq!(p.percents().last(), Some(&80), "{:?}", p.said);
        assert!(p.sizes.len() <= 3, "{:?}", p.said);
    }

    #[test]
    fn a_game_the_card_holds_up_at_half_the_rate_is_not_left_there_after_the_processor_held_it_up_too() {
        let game = Game { always: 4.0, pixels: 10.0, ..GAME };
        let mut p = Played::new();
        p.halved(Game { processor: 14.0, ..game }, 900.0, 2);
        assert_eq!((p.size.percent(), p.size.slower), (100, 2), "{:?}", p.sizes);
        p.halved(game, 2700.0, 2);
        assert!(p.sizes.iter().any(|(at, s)| *at > 900.0 && *s < 100), "{:?} {:?}", p.sizes, p.said);
    }

    #[test]
    fn a_runtime_slow_to_go_back_to_every_frame_is_waited_for_at_each_size() {
        let game = Game { always: 7.0, pixels: 5.5, ..GAME };
        let mut p = Played::new();
        let mut fits = 0.0;
        while p.at < 600.0 {
            let part = f64::from(p.size.percent()) / 100.0;
            fits = if game.always + game.pixels * part * part < 10.6 { fits + 0.5 } else { 0.0 };
            p.halved(game, 0.5, if fits > 11.0 { 1 } else { 2 });
        }
        assert_eq!(p.percents(), [100, 90, 80], "{:?} {:?}", p.sizes, p.said);
    }

    #[test]
    fn one_hitch_in_a_game_that_keeps_up_is_nothing_whenever_it_comes() {
        for long in [0.2, 0.3, 0.35, 0.4, 0.45, 0.6] {
            for start in 0..60 {
                let (mut size, from) = (Automatic::default(), 20.0 + f64::from(start) * 0.05);
                for i in 0..90 * 60u64 {
                    let at = i as f64 * 0.011_111;
                    let new = !(from..from + long).contains(&at);
                    assert!(size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new, card: (at as u64, Some(0.95)) }).is_none(), "{long} {start}");
                }
            }
        }
    }

    #[test]
    fn a_game_the_processor_holds_up_unevenly_after_the_card_did_has_its_size_back() {
        for (by, every) in [(0.1, 1.0), (0.1, 5.0), (0.2, 1.0), (0.2, 5.0)] {
            for seed in 1..=10 {
                let mut p = Played::new();
                p.play(HEAVY, 120.0);
                assert_eq!(p.size.percent(), 80);
                let p = uneven(p, Game { processor: 16.0, ..HEAVY }.at_card(6.0), by, every, 1800.0, seed * 7919);
                assert_eq!(p.size.percent(), 100, "{by} {every} {seed}: {:?} {:?}", p.sizes, p.said);
                assert!(p.sizes.len() <= 9, "{by} {every} {seed}: {:?}", p.sizes);
            }
        }
    }

    #[test]
    fn it_grows_again_with_room_to_spare_and_one_step_at_a_time() {
        let mut p = Played::new();
        p.play(HEAVY, 120.0);
        assert_eq!(p.size.percent(), 80);
        let from = p.at;
        p.play(GAME, 600.0);
        assert_eq!(p.percents()[1..], [80, 90, 100], "{:?}", p.said);
        assert!(p.sizes[2].0 - from > 20.0, "{:?}", p.sizes);
        assert!(p.sizes[2..].windows(2).all(|s| s[1].0 - s[0].0 > 20.0), "{:?}", p.sizes);
    }

    /// A game whose load goes up and down between what fits and what does not.
    #[test]
    fn it_does_not_swing_to_and_fro() {
        let mut p = Played::new();
        for _ in 0..60 {
            p.play(HEAVY.at_card(13.0), 30.0).play(GAME, 30.0);
        }
        assert!(p.sizes.len() <= 5, "{:?}", p.sizes);
        for (heavy, light) in [(30.0, 30.0), (60.0, 60.0), (20.0, 40.0)] {
            let mut p = Played::new();
            while p.at < 3600.0 {
                p.play(Game { processor: 16.0, ..HEAVY }.at_card(15.5), heavy).play(GAME, light);
            }
            assert!(p.sizes.len() <= 20, "{heavy} {light}: {:?}", p.sizes);
        }
        // At one load there is one size, which is found and kept.
        for card in 100..=200 {
            let mut p = Played::new();
            p.play(HEAVY.at_card(f64::from(card) / 10.0), 3600.0);
            assert!(p.sizes.len() <= 4, "{card}: {:?} {:?}", p.sizes, p.said);
        }
    }

    #[test]
    fn a_size_it_could_not_keep_is_tried_ever_more_seldom() {
        let mut size = Automatic { at: 1, ..Automatic::default() };
        let (mut read, mut at, mut tries) = (0, 0i64, Vec::new());
        // Its load says there is room at the larger size, and there is none.
        while at < 7200 * SECOND {
            at += PERIOD;
            read += u64::from(at / SECOND != (at - PERIOD) / SECOND);
            let new = size.percent() == 90 || read % 2 == 0 || at / PERIOD % 2 == 0;
            if size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new, card: (read, Some(0.6)) }).is_some() && size.percent() == 100 {
                tries.push(at / SECOND);
            }
        }
        let gaps: Vec<i64> = tries.windows(2).map(|t| t[1] - t[0]).collect();
        assert!(gaps.len() > 5 && gaps.windows(2).all(|g| g[1] + 5 > g[0]) && *gaps.last().unwrap() >= 600, "{gaps:?}");
    }

    /// Whatever the game does, for an engine that is slow to give back what it drew into.
    #[test]
    fn changes_are_ten_seconds_apart_and_only_so_many() {
        for (heavy, waits, each) in [15.5, 18.0, 26.0].into_iter().flat_map(|h| [(h, false, 1), (h, true, 1), (h, false, 2)]) {
            for seconds in [7.0, 15.0, 40.0, 100.0] {
                let mut p = Played::new();
                while p.at < 7200.0 {
                    p.halved(Game { processor: 12.0, waits, ..HEAVY }.at_card(heavy), seconds, each).play(GAME, seconds);
                }
                assert!(p.sizes[1..].windows(2).all(|s| s[1].0 - s[0].0 >= 9.9), "{:?}", p.sizes);
                assert!(p.sizes.iter().all(|(from, _)| p.sizes.iter().filter(|(at, _)| (*from..*from + 3600.0).contains(at)).count() <= 19), "{:?}", p.sizes);
            }
        }
    }

    #[test]
    fn a_level_that_loads_does_not_count() {
        let mut size = Automatic::default();
        // A picture now and then, with the card at work.
        for i in 0..20_000u64 {
            let frame = Frame { step: PERIOD, goal: PERIOD, told: true, new: i % 40 == 0, card: (i / 90, Some(0.95)) };
            assert_eq!(size.next(frame), None);
        }
    }

    #[test]
    fn a_menu_or_a_pause_in_play_starts_the_judging_anew() {
        let mut size = Automatic::default();
        for i in 0..20_000u64 {
            // Four seconds of heavy play at a time.
            if i % 360 == 0 {
                size.away();
            }
            let frame = Frame { step: PERIOD, goal: PERIOD, told: true, new: i % 2 == 0, card: (i / 90, Some(0.95)) };
            assert_eq!(size.next(frame), None);
        }
    }

    #[test]
    fn without_readings_of_the_card_the_size_stays() {
        for card in [(0, None), (7, Some(0.95))] {
            let mut size = Automatic::default();
            assert!((0..20_000).all(|i| size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new: i % 2 == 0, card }).is_none()));
        }
        let mut size = Automatic::default();
        assert!((0..20_000).all(|i| size.next(Frame { step: PERIOD, goal: PERIOD, told: true, new: i % 2 == 0, card: (i / 90, None) }).is_none()));
    }

    #[test]
    fn the_goal_is_what_the_runtime_says_of_the_headset_whatever_it_makes_of_its_frames() {
        let mut goal = Goal::default();
        assert_eq!(goal.next(2 * PERIOD, Some(90.0)), Some(PERIOD));
        assert_eq!(goal.next(2 * PERIOD, Some(120.0)), Some(8_333_333));
        // One that says nonsense says nothing.
        assert_eq!(goal.next(PERIOD, Some(0.0)), Some(PERIOD));
    }

    #[test]
    fn without_that_the_goal_is_the_shortest_frame_until_the_player_sets_another_rate() {
        let (fast, slow) = (8_333_333, PERIOD);
        let mut goal = Goal::default();
        let mut go = |period: i64, seconds: i64| (0..seconds * SECOND / period).fold(0, |_, _| goal.next(period, None).unwrap());
        assert_eq!(go(fast, 5), fast);
        // Halved, for however long.
        assert_eq!(go(2 * fast, 600), fast);
        assert_eq!(go(3 * fast, 600), fast);
        assert_eq!(go(slow, 50), fast);
        assert_eq!(go(slow, 20), slow);
        assert_eq!(go(fast, 3), fast);
        // One odd frame is none.
        assert_eq!(goal.next(fast / 2, None), Some(fast));
    }

    impl Game {
        /// Its card's milliseconds at all of the size, in the same shares.
        fn at_card(self, ms: f64) -> Game {
            let scale = ms / (self.always + self.pixels);
            Game { always: self.always * scale, pixels: self.pixels * scale, ..self }
        }
    }
}
