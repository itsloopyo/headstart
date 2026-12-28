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
const PIXELS: u32 = 8;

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

/// The sizes Automatic goes between. Under the last one the text in a game is hard to read, and little is won: a part of the
/// card's work does not shrink with the picture.
const STEPS: [u32; 5] = [100, 90, 80, 70, 60];
/// What is judged at a time, and how many of the card's readings are in it. The first is partly of the time before.
const JUDGED: i64 = 3 * SECOND;
const READINGS: usize = 2;
/// A game that has nothing new for so long loads or saves.
const LOADS: i64 = SECOND / 4;
/// The engine makes its pictures anew after a change, and its histories fill again.
const SETTLES: i64 = 2 * SECOND;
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
/// How long a game keeps up before that, and how long a size that did not help is not tried again. Each is twice as long after
/// each time in a row it came to nothing.
const CALM: i64 = 20 * SECOND;
const RESTS: i64 = 60 * SECOND;
const AT_MOST: i64 = 600 * SECOND;
/// A game that falls behind with the card not busy may still gain by a smaller picture: it may take each one through memory. Only
/// trying shows it, once the game has been behind for so long, and far more seldom, as mostly the processor or a cap is why.
const BEHIND: i64 = 15 * SECOND;
const GUESSES: i64 = 600 * SECOND;

/// One of the headset's frames in which the player was inside the game.
#[derive(Clone, Copy)]
pub struct Frame {
    /// Since the last one, in nanoseconds.
    pub step: i64,
    /// How long one is at the headset's own rate.
    pub goal: i64,
    /// It has a new picture of the game's.
    pub new: bool,
    /// How often the card's load has been read, and what the last reading was.
    pub card: (u64, Option<f64>),
}

#[derive(Clone, Copy, PartialEq, Debug)]
struct Seen {
    /// New pictures for each of the headset's frames at its own rate.
    pace: f64,
    /// The share of the time that the game had the card at work.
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
    since_new: i64,
    read: Option<u64>,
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
    /// How long it has kept up, and has to before a larger size is tried.
    calm: i64,
    calms: i64,
    /// How long no smaller size is tried, and how long that will be the next time.
    rest: i64,
    rests: i64,
    /// The same for a size tried though the card was not busy.
    guesses: i64,
    /// How long it has not kept up, and how long the card has had room for the next larger size.
    behind: i64,
    roomy: i64,
    /// How long the last window was.
    watched: i64,
}

impl Default for Automatic {
    fn default() -> Automatic {
        Automatic { at: 0, settles: 0, window: Window::default(), held: None, trial: None, calm: 0, calms: CALM, rest: 0, rests: RESTS, guesses: GUESSES, behind: 0, roomy: 0, watched: 0 }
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
        if self.settles > 0 {
            self.settles -= frame.step;
            return None;
        }
        let seen = self.watch(frame)?;
        self.judge(seen)
    }

    fn watch(&mut self, f: Frame) -> Option<Seen> {
        let w = &mut self.window;
        if w.goal != f.goal {
            *w = Window { goal: f.goal, ..Window::default() };
        }
        w.nanos += f.step;
        w.since_new = if f.new { 0 } else { w.since_new + f.step };
        w.new += u32::from(f.new);
        if w.since_new > LOADS {
            self.away();
            return None;
        }
        // The first reading that comes is of the time before as well.
        match w.read {
            None => w.read = Some(f.card.0 + 1),
            Some(read) if f.card.0 > read => {
                w.read = Some(f.card.0);
                w.cards.extend(f.card.1);
            }
            _ => {}
        }
        if w.nanos < JUDGED || w.cards.len() < READINGS {
            return None;
        }
        let w = std::mem::take(w);
        let pace = (f64::from(w.new) * w.goal as f64 / w.nanos as f64).min(1.0);
        self.window.nanos = 0;
        (self.calm, self.behind) = if pace >= KEEPS { (self.calm + w.nanos, 0) } else { (0, self.behind + w.nanos) };
        if let Some(Trial::Larger { left, .. } | Trial::Smaller { left, .. }) = &mut self.trial {
            *left -= w.nanos;
        }
        self.watched = w.nanos;
        Some(Seen { pace, card: w.cards.iter().sum::<f64>() / w.cards.len() as f64 })
    }

    fn judge(&mut self, seen: Seen) -> Option<String> {
        let before_last = std::mem::replace(&mut self.held, (!seen.keeps_up()).then_some(seen));
        match self.trial {
            Some(Trial::Smaller { from, before, left }) => {
                if seen.keeps_up() || seen.pace >= before.pace * HELPS {
                    (self.trial, self.rests, self.guesses) = (None, RESTS, GUESSES);
                    if !before.held_by_card() {
                        // The card's load does not say when a larger one would do.
                        self.calms = AT_MOST;
                    }
                    return None;
                }
                if before.skips() && seen.needs() > KEEPS && self.at + 1 < STEPS.len() {
                    return Some(self.go(self.at + 1, seen, "it still has a picture for every second frame or third only"));
                }
                if before.skips() && left > 0 {
                    return None;
                }
                self.trial = None;
                if before.held_by_card() {
                    (self.rest, self.rests) = (self.rests, (self.rests * 2).min(AT_MOST));
                } else {
                    (self.rest, self.guesses) = (self.guesses, self.guesses.saturating_mul(2));
                }
                Some(self.go(from, seen, "smaller ones did not help"))
            }
            Some(Trial::Larger { before, .. }) if !seen.keeps_up() && (before.keeps_up() || seen.pace * HELPS <= before.pace) => {
                self.trial = None;
                self.calms = (self.calms * 2).min(AT_MOST);
                Some(self.go(self.at + 1, seen, "it does not keep up with larger ones"))
            }
            Some(Trial::Larger { left, .. }) => {
                if left <= 0 {
                    (self.trial, self.calms) = (None, (self.calms / 2).max(CALM));
                }
                None
            }
            None => {
                // Also where it is behind and the card is no longer why: small pictures would then be for nothing.
                let larger = self.at.checked_sub(1).filter(|&to| seen.card * self.pixels_from(to) <= ROOM);
                self.roomy = if larger.is_some() { self.roomy + self.watched } else { 0 };
                if let Some(larger) = larger.filter(|_| self.roomy >= self.calms) {
                    self.trial = Some(Trial::Larger { left: RESTS, before: seen });
                    return Some(self.go(larger, seen, "the graphics card has room for larger ones"));
                }
                if seen.keeps_up() {
                    if self.calm >= CALM && self.rest <= AT_MOST {
                        self.rest = 0;
                    }
                    return None;
                }
                // Twice in a row, so that a moment does not count.
                let last = before_last.filter(|_| self.rest == 0 && self.at + 1 < STEPS.len())?;
                let before = Seen { pace: (last.pace + seen.pace) / 2.0, card: (last.card + seen.card) / 2.0 };
                if !(last.held_by_card() && seen.held_by_card() && before.held_by_card()) {
                    // A picture for every second frame is a runtime's doing, or a cap's.
                    if before.held_by_card() || seen.skips() || last.skips() || before.skips() || self.behind < BEHIND {
                        return None;
                    }
                    let to = (self.at + 2).min(STEPS.len() - 1);
                    self.trial = Some(Trial::Smaller { from: self.at, before, left: NOTICES });
                    return Some(self.go(to, before, "it falls behind though the graphics card is not busy, which smaller ones may help"));
                }
                // The largest that could be enough, if all of the card's work shrank with the picture.
                let to = (self.at + 1..STEPS.len()).find(|&to| before.needs() * self.pixels_from(to) <= KEEPS).unwrap_or(STEPS.len() - 1);
                self.trial = Some(Trial::Smaller { from: self.at, before, left: NOTICES });
                Some(self.go(to, before, "the graphics card holds the game up"))
            }
        }
    }

    /// How many times as many pixels a picture has at the step `to`.
    fn pixels_from(&self, to: usize) -> f64 {
        (f64::from(STEPS[to]) / f64::from(STEPS[self.at])).powi(2)
    }

    fn go(&mut self, to: usize, seen: Seen, why: &str) -> String {
        let line = format!("{why} ({:.0}% of the headset's frames had a new picture, and the game kept the graphics card {:.0}% busy at {}% of the size)", seen.pace * 100.0, seen.card * 100.0, STEPS[self.at]);
        (self.at, self.settles) = (to, SETTLES);
        (self.calm, self.behind, self.roomy) = (0, 0, 0);
        self.away();
        line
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
                let frame = Frame { step: self.goal * each, goal: self.goal, new, card: (self.read, Some((card / takes).min(1.0) * 0.97)) };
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
        assert_eq!(p.percents(), [100, 70, 60], "{:?}", p.said);
        // As large as it can be, and no smaller.
        let mut p = Played::new();
        p.play(Game { always: 3.0, pixels: 9.5, ..GAME }, 1800.0);
        assert_eq!(p.percents(), [100, 90], "{:?}", p.said);
    }

    #[test]
    fn a_game_that_keeps_up_keeps_its_size() {
        assert_eq!(Played::new().play(GAME, 1800.0).percents(), [100]);
        assert_eq!(Played::new().play(Game { always: 4.0, pixels: 6.8, ..GAME }, 1800.0).percents(), [100]);
    }

    /// It was made smaller for seconds only, and ever more seldom.
    fn only_tried(p: &Played) {
        assert!(p.sizes[1].0 > 15.0 && p.sizes.iter().step_by(2).all(|(_, s)| *s == 100), "{:?}", p.sizes);
        let small: Vec<_> = p.sizes[1..].chunks(2).collect();
        assert!(small.iter().all(|c| c.len() == 2 && c[1].0 - c[0].0 < 6.0), "{:?}", p.sizes);
        assert!(small.windows(2).all(|c| c[1][0].0 - c[0][0].0 > 600.0) && small.len() <= 4, "{:?}", p.sizes);
    }

    #[test]
    fn a_game_the_processor_holds_up_keeps_its_size_but_for_a_try_in_a_long_while() {
        let mut p = Played::new();
        only_tried(p.play(Game { processor: 16.0, ..HEAVY }.at_card(9.0), 7200.0));
        assert_eq!(p.sizes.len(), 9, "{:?}", p.sizes);
        // None where it waits for the headset with every picture, and so shows every second frame.
        assert_eq!(Played::new().play(Game { processor: 16.0, waits: true, ..GAME }, 1800.0).percents(), [100]);
    }

    #[test]
    fn a_cap_of_the_games_own_keeps_the_size() {
        for cap in [30.0, 45.0] {
            assert_eq!(Played::new().play(Game { cap, ..GAME }, 1800.0).percents(), [100], "{cap}");
        }
        // One that is no part of the headset's rate looks like a slow processor.
        only_tried(Played::new().play(Game { cap: 60.0, ..GAME }, 7200.0));
        only_tried(Played::new().play(Game { cap: 60.0, ..GAME }.at_card(12.0), 7200.0));
    }

    /// Left 4 Dead 2 as it was measured at 100, 85 and 70%: 84.5, 85.9 and 89.3 pictures a second, each copied through memory.
    #[test]
    fn a_game_that_copies_its_pictures_through_memory_is_made_smaller_with_the_card_not_busy() {
        let mut p = Played::new();
        for _ in 0..1800 {
            let part = f64::from(p.size.percent()) / 100.0;
            p.play(Game { processor: 1000.0 / (93.9 - 9.4 * part * part), ..GAME }.at_card(5.0), 1.0);
        }
        assert_eq!(p.percents()[..2], [100, 80], "{:?}", p.said);
        let large: f64 = p.sizes[1..].windows(2).filter(|s| s[0].1 > 90).map(|s| s[1].0 - s[0].0).sum();
        assert!(large < 30.0 && p.sizes.len() <= 10, "{:?} {:?}", p.sizes, p.said);
    }

    #[test]
    fn a_game_that_the_processor_holds_up_after_the_card_did_has_its_size_back() {
        let mut p = Played::new();
        p.play(HEAVY, 120.0);
        assert_eq!(p.size.percent(), 60);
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
        assert!(gaps[0] > 60.0 && gaps[1] > 120.0 && gaps[2] > 240.0 && gaps[3] > 480.0 && gaps[4..].iter().all(|g| (600.0..640.0).contains(g)), "{gaps:?}");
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
    fn it_grows_again_with_room_to_spare_and_one_step_at_a_time() {
        let mut p = Played::new();
        p.play(HEAVY, 120.0);
        assert_eq!(p.size.percent(), 60);
        let from = p.at;
        p.play(GAME, 600.0);
        assert_eq!(p.percents()[2..], [60, 70, 80, 90, 100], "{:?}", p.said);
        assert!(p.sizes[3].0 - from > 20.0, "{:?}", p.sizes);
        assert!(p.sizes[3..].windows(2).all(|s| s[1].0 - s[0].0 > 20.0), "{:?}", p.sizes);
    }

    /// A game whose load goes up and down between what fits and what does not.
    #[test]
    fn it_does_not_swing_to_and_fro() {
        let mut p = Played::new();
        for _ in 0..60 {
            p.play(HEAVY.at_card(13.0), 30.0).play(GAME, 30.0);
        }
        assert!(p.sizes.len() < 60 / 2, "{:?}", p.sizes);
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
            if size.next(Frame { step: PERIOD, goal: PERIOD, new, card: (read, Some(0.6)) }).is_some() && size.percent() == 100 {
                tries.push(at / SECOND);
            }
        }
        let gaps: Vec<i64> = tries.windows(2).map(|t| t[1] - t[0]).collect();
        assert!(gaps.len() > 5 && gaps.windows(2).all(|g| g[1] + 5 > g[0]) && *gaps.last().unwrap() >= 600, "{gaps:?}");
    }

    #[test]
    fn a_level_that_loads_does_not_count() {
        let mut size = Automatic::default();
        // A picture now and then, with the card at work.
        for i in 0..20_000u64 {
            let frame = Frame { step: PERIOD, goal: PERIOD, new: i % 40 == 0, card: (i / 90, Some(0.95)) };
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
            let frame = Frame { step: PERIOD, goal: PERIOD, new: i % 2 == 0, card: (i / 90, Some(0.95)) };
            assert_eq!(size.next(frame), None);
        }
    }

    #[test]
    fn without_readings_of_the_card_the_size_stays() {
        for card in [(0, None), (7, Some(0.95))] {
            let mut size = Automatic::default();
            assert!((0..20_000).all(|i| size.next(Frame { step: PERIOD, goal: PERIOD, new: i % 2 == 0, card }).is_none()));
        }
        let mut size = Automatic::default();
        assert!((0..20_000).all(|i| size.next(Frame { step: PERIOD, goal: PERIOD, new: i % 2 == 0, card: (i / 90, None) }).is_none()));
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
