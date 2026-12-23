// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! When the screen in the headset is up and what it shows. SteamVR is behind [`SteamVr`] and
//! [`Link`], and the games' pictures behind [`Pictures`], so the rules run against made-up ones.

use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use crate::head::Matrix;
use crate::picture::{Block, Picture, Pictures};

/// How wide the screen is in the headset, in metres.
pub const WIDTH: f32 = 2.8;
/// How far in front of the centre it stands, in metres.
pub const DISTANCE: f32 = 2.4;

/// How long after SteamVR was not there, or refused, it is asked again.
const RETRY: Duration = Duration::from_secs(3);
/// A picture whose frame count has stood still this long is not being shown.
const STILL: Duration = Duration::from_secs(1);
/// How often the screen's height is checked while it is up: SteamVR may learn the picture's
/// size only after it was given.
const SHAPE_EVERY: Duration = Duration::from_secs(1);
/// How far from the height asked for the screen's may be, as a share of it.
const SHAPE_SLACK: f32 = 0.01;

pub type Log = Box<dyn Fn(&str) + Send>;

/// Why there is no link to SteamVR.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Refused {
    NotInstalled,
    NotRunning,
    /// In SteamVR's words, or Windows'.
    Other(String),
}

/// The SteamVR installed on this PC, whether or not it runs.
pub trait SteamVr {
    type Link: Link;
    /// Joins a SteamVR that runs. Never starts it.
    fn join(&mut self) -> Result<Self::Link, Refused>;
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Event {
    /// SteamVR is closing and waits for the apps joined to it.
    Quit,
    /// The seated centre moved, by whoever moved it.
    Recentred,
}

/// SteamVR while it runs, with HeadStart's screen in it. Dropping it takes the screen away and
/// leaves SteamVR.
pub trait Link {
    fn event(&mut self) -> Option<Event>;
    /// Gives the screen this picture and has it up.
    fn show(&mut self, picture: &Picture) -> Result<(), String>;
    fn hide(&mut self) -> Result<(), String>;
    /// Stands the screen in front of the seated centre as it is now.
    fn place(&mut self) -> Result<(), String>;
    /// How high SteamVR draws the screen, in metres.
    fn height(&mut self) -> Result<f32, String>;
    /// How wide a dot of the picture is drawn against its height; 1 until it is set.
    fn set_dot_aspect(&mut self, aspect: f32) -> Result<(), String>;
    /// Where the headset is from the seated centre, None while it is not tracked.
    fn head(&mut self) -> Option<Matrix>;
    /// Makes where the headset is now the seated centre.
    fn recenter(&mut self);
}

/// What the player is told.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum State {
    NotInstalled,
    NotRunning,
    /// No game shows a picture for the headset.
    Waiting,
    /// This process's picture is on the screen.
    Showing(u32),
    /// Why the screen is not up, in English.
    Failed(String),
}

impl From<Refused> for State {
    fn from(refused: Refused) -> State {
        match refused {
            Refused::NotInstalled => State::NotInstalled,
            Refused::NotRunning => State::NotRunning,
            Refused::Other(why) => State::Failed(why),
        }
    }
}

impl State {
    /// For the log.
    fn said(&self) -> String {
        match self {
            State::NotInstalled => "headset: SteamVR is not installed".into(),
            State::NotRunning => "headset: SteamVR is not running".into(),
            State::Waiting => "headset: joined SteamVR, and no game shows a picture for the headset".into(),
            State::Showing(pid) => format!("headset: the picture of process {pid} is on the screen in the headset"),
            State::Failed(why) => format!("headset: the screen is not up: {why}"),
        }
    }
}

/// A game's picture as last read, and when its frame count last moved.
#[derive(Default)]
struct Seen {
    picture: Option<Picture>,
    frames: Option<u64>,
    moved: Option<Instant>,
}

impl Seen {
    fn take(&mut self, now: Instant, block: Block) {
        match block {
            Block::Torn => {}
            Block::Empty => self.picture = None,
            Block::Picture(p) => {
                if self.frames.is_some_and(|f| f != p.frames) {
                    self.moved = Some(now);
                }
                self.frames = Some(p.frames);
                self.picture = Some(p);
            }
        }
    }

    fn live(&self, now: Instant) -> Option<Picture> {
        self.picture.filter(|_| self.moved.is_some_and(|at| now.duration_since(at) < STILL))
    }
}

struct Up {
    pid: u32,
    picture: Picture,
    shape_at: Instant,
}

pub struct Screen<V: SteamVr, P> {
    steamvr: V,
    pictures: P,
    link: Option<V::Link>,
    join_at: Option<Instant>,
    seen: BTreeMap<u32, Seen>,
    up: Option<Up>,
    /// The headset has been centred by itself since SteamVR started.
    centred: Arc<AtomicBool>,
    recentred: bool,
    /// The screen's height could not be put right, which is said once.
    misshapen: bool,
    /// None until the first look, so that what that finds is logged whatever it is.
    state: Option<State>,
    log: Log,
}

impl<V: SteamVr, P: Pictures> Screen<V, P> {
    pub fn new(steamvr: V, pictures: P, centred: Arc<AtomicBool>, log: Log) -> Screen<V, P> {
        Screen { steamvr, pictures, link: None, join_at: None, seen: BTreeMap::new(), up: None, centred, recentred: false, misshapen: false, state: None, log }
    }

    pub fn state(&self) -> &State {
        self.state.as_ref().unwrap_or(&State::Waiting)
    }

    /// Whether the centre has moved since this was last asked.
    pub fn take_recentred(&mut self) -> bool {
        std::mem::take(&mut self.recentred)
    }

    /// Where the headset is while the screen is up.
    pub fn head(&mut self) -> Option<Matrix> {
        self.up.as_ref()?;
        self.link.as_mut()?.head()
    }

    /// One look at the pictures of `games` and at SteamVR. `recenter` is the player's press.
    pub fn look(&mut self, now: Instant, games: &[u32], recenter: bool) {
        // Read with SteamVR gone too, so that a picture that is live as SteamVR comes back goes
        // up at once.
        let live = self.live(now, games);
        let state = match self.follow(now, live, recenter) {
            Ok(state) => state,
            Err(refused) => {
                if refused == Refused::NotRunning {
                    self.centred.store(false, Ordering::Relaxed);
                }
                self.leave(now);
                refused.into()
            }
        };
        if self.state.as_ref() != Some(&state) {
            (self.log)(&state.said());
            self.state = Some(state);
        }
    }

    /// Joins SteamVR where it is not joined, and has the screen show `live`.
    fn follow(&mut self, now: Instant, live: Result<Option<(u32, Picture)>, String>, recenter: bool) -> Result<State, Refused> {
        if self.link.is_none() {
            if self.join_at.is_some_and(|at| now < at) {
                return Ok(self.state().clone());
            }
            self.link = Some(self.steamvr.join()?);
        }
        let link = self.link.as_mut().expect("joined just above");
        while let Some(event) = link.event() {
            match event {
                Event::Quit => return Err(Refused::NotRunning),
                Event::Recentred => {
                    link.place().map_err(Refused::Other)?;
                    self.recentred = true;
                }
            }
        }
        let (pid, picture) = match live {
            Ok(Some(live)) => live,
            Ok(None) => return self.take_down(State::Waiting),
            Err(why) => return self.take_down(State::Failed(why)),
        };
        let same = |up: &Up| up.pid == pid && Picture { frames: 0, ..up.picture } == Picture { frames: 0, ..picture };
        if !self.up.as_ref().is_some_and(same) {
            link.show(&picture).map_err(Refused::Other)?;
            self.up = Some(Up { pid, picture, shape_at: now });
        }
        let up = self.up.as_mut().expect("shown just above");
        if now >= up.shape_at {
            up.shape_at = now + SHAPE_EVERY;
            if let Some(why) = keep_shape(link, &picture).map_err(Refused::Other)?.filter(|_| !self.misshapen) {
                self.misshapen = true;
                (self.log)(&why);
            }
        }
        // The first centre waits for the headset to be tracked.
        if recenter || (!self.centred.load(Ordering::Relaxed) && link.head().is_some()) {
            link.recenter();
            link.place().map_err(Refused::Other)?;
            self.centred.store(true, Ordering::Relaxed);
            self.recentred = true;
        }
        Ok(State::Showing(pid))
    }

    /// Takes the screen down and leaves SteamVR.
    pub fn close(mut self) {
        if self.link.take().is_some() {
            (self.log)("headset: took the screen down and left SteamVR");
        }
    }

    fn take_down(&mut self, state: State) -> Result<State, Refused> {
        if self.up.take().is_some() {
            self.link.as_mut().expect("a screen is up only in a joined SteamVR").hide().map_err(Refused::Other)?;
        }
        Ok(state)
    }

    fn leave(&mut self, now: Instant) {
        self.up = None;
        self.recentred = false;
        self.link = None;
        self.join_at = Some(now + RETRY);
    }

    /// The picture to show: the one that is up while its game still shows it, else the first
    /// game's that does. A block that does not read is said only when no other game shows one.
    fn live(&mut self, now: Instant, games: &[u32]) -> Result<Option<(u32, Picture)>, String> {
        self.pictures.keep(games);
        self.seen.retain(|pid, _| games.contains(pid));
        let mut unread = None;
        let mut live = Vec::new();
        for &pid in games {
            match self.pictures.read(pid) {
                Ok(block) => {
                    let seen = self.seen.entry(pid).or_default();
                    seen.take(now, block);
                    live.extend(seen.live(now).map(|p| (pid, p)));
                }
                Err(e) => unread = Some(e),
            }
        }
        let up = self.up.as_ref().map(|u| u.pid);
        match live.iter().find(|(pid, _)| Some(*pid) == up).or(live.first()) {
            Some(found) => Ok(Some(*found)),
            None => unread.map_or(Ok(None), Err),
        }
    }
}

/// Has the screen come out in one eye's shape, whichever shape SteamVR takes from a picture of
/// both. Says what it could not put right.
fn keep_shape(link: &mut impl Link, picture: &Picture) -> Result<Option<String>, String> {
    let wanted = WIDTH * picture.height as f32 / (picture.width as f32 / 2.0);
    let right = |height: f32| (height / wanted - 1.0).abs() <= SHAPE_SLACK;
    if right(link.height()?) {
        return Ok(None);
    }
    // From square dots, whatever an earlier picture needed.
    link.set_dot_aspect(1.0)?;
    let square = link.height()?;
    if right(square) {
        return Ok(None);
    }
    if square > 0.0 {
        link.set_dot_aspect(square / wanted)?;
        if right(link.height()?) {
            return Ok(None);
        }
        link.set_dot_aspect(1.0)?;
    }
    Ok(Some(format!("headset: SteamVR says the screen is {square} m high, not {wanted} m, and did not change it when asked")))
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::collections::VecDeque;
    use std::rc::Rc;

    use super::*;

    const GAME: u32 = 40;
    const OTHER: u32 = 50;
    const LEVEL: Matrix = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]];

    /// A SteamVR of the test's own, and what was done to it.
    #[derive(Default)]
    struct World {
        refuses: Option<Refused>,
        events: VecDeque<Event>,
        joins: usize,
        joined: bool,
        shown: Option<Picture>,
        shows: usize,
        places: usize,
        recenters: usize,
        show_fails: Option<String>,
        tracked: bool,
        /// How much of the picture's width SteamVR takes as the screen's: a half, or all of it.
        takes: f32,
        ignores_aspect: bool,
        aspect: f32,
        blocks: BTreeMap<u32, Result<Block, String>>,
        log: Vec<String>,
    }

    #[derive(Clone)]
    struct Fake(Rc<RefCell<World>>);

    struct FakeLink(Rc<RefCell<World>>);

    impl SteamVr for Fake {
        type Link = FakeLink;
        fn join(&mut self) -> Result<FakeLink, Refused> {
            let mut w = self.0.borrow_mut();
            w.joins += 1;
            if let Some(refused) = &w.refuses {
                return Err(refused.clone());
            }
            assert!(!w.joined, "joined twice");
            w.joined = true;
            w.aspect = 1.0;
            Ok(FakeLink(self.0.clone()))
        }
    }

    impl Link for FakeLink {
        fn event(&mut self) -> Option<Event> {
            self.0.borrow_mut().events.pop_front()
        }
        fn show(&mut self, picture: &Picture) -> Result<(), String> {
            let mut w = self.0.borrow_mut();
            if let Some(why) = &w.show_fails {
                return Err(why.clone());
            }
            w.shown = Some(*picture);
            w.shows += 1;
            Ok(())
        }
        fn hide(&mut self) -> Result<(), String> {
            self.0.borrow_mut().shown = None;
            Ok(())
        }
        fn place(&mut self) -> Result<(), String> {
            self.0.borrow_mut().places += 1;
            Ok(())
        }
        fn height(&mut self) -> Result<f32, String> {
            let w = self.0.borrow();
            let p = w.shown.expect("a height is asked only of a screen that is up");
            let aspect = if w.ignores_aspect { 1.0 } else { w.aspect };
            Ok(WIDTH * p.height as f32 / (p.width as f32 * w.takes) / aspect)
        }
        fn set_dot_aspect(&mut self, aspect: f32) -> Result<(), String> {
            self.0.borrow_mut().aspect = aspect;
            Ok(())
        }
        fn head(&mut self) -> Option<Matrix> {
            self.0.borrow().tracked.then_some(LEVEL)
        }
        fn recenter(&mut self) {
            self.0.borrow_mut().recenters += 1;
        }
    }

    impl Drop for FakeLink {
        fn drop(&mut self) {
            let mut w = self.0.borrow_mut();
            w.joined = false;
            w.shown = None;
        }
    }

    impl Pictures for Fake {
        fn read(&mut self, pid: u32) -> Result<Block, String> {
            self.0.borrow().blocks.get(&pid).cloned().unwrap_or(Ok(Block::Empty))
        }
        fn keep(&mut self, _pids: &[u32]) {}
    }

    /// The screen under test, the world it runs in and the time there.
    struct Bench {
        world: Rc<RefCell<World>>,
        screen: Screen<Fake, Fake>,
        centred: Arc<AtomicBool>,
        now: Instant,
    }

    const WIDE: Picture = Picture { handle: 7, width: 3840, height: 1080, frames: 1 };

    impl Bench {
        fn new() -> Bench {
            let world = Rc::new(RefCell::new(World { takes: 0.5, tracked: true, ..World::default() }));
            let centred = Arc::new(AtomicBool::new(false));
            // The log is Send for the real thread; a test's stays on its own.
            let log = {
                struct Here(Rc<RefCell<World>>);
                // SAFETY: the bench and its screen never leave the test's thread.
                unsafe impl Send for Here {}
                let here = Here(world.clone());
                Box::new(move |line: &str| {
                    let here = &here;
                    here.0.borrow_mut().log.push(line.to_string());
                })
            };
            let screen = Screen::new(Fake(world.clone()), Fake(world.clone()), centred.clone(), log);
            Bench { world, screen, centred, now: Instant::now() }
        }

        /// Looks every tenth of a second for `seconds`, each game's frames counting up meanwhile
        /// where `playing`.
        fn run(&mut self, seconds: f64, playing: bool) -> State {
            for _ in 0..(seconds * 10.0).round() as u32 {
                self.now += Duration::from_millis(100);
                if playing {
                    for block in self.world.borrow_mut().blocks.values_mut() {
                        if let Ok(Block::Picture(p)) = block {
                            p.frames += 1;
                        }
                    }
                }
                self.screen.look(self.now, &[GAME, OTHER], false);
            }
            self.screen.state().clone()
        }

        fn shows(&self, pid: u32, picture: Picture) {
            self.world.borrow_mut().blocks.insert(pid, Ok(Block::Picture(picture)));
        }

        fn playing() -> Bench {
            let mut b = Bench::new();
            b.shows(GAME, WIDE);
            assert_eq!(b.run(1.0, true), State::Showing(GAME));
            b
        }
    }

    #[test]
    fn steamvr_that_is_not_running_is_asked_every_few_seconds_and_joined_once_it_runs() {
        let mut b = Bench::new();
        b.world.borrow_mut().refuses = Some(Refused::NotRunning);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(10.0, true), State::NotRunning);
        assert_eq!(b.world.borrow().joins, 4, "at 0, 3, 6 and 9 seconds");
        assert_eq!(b.world.borrow().log, ["headset: SteamVR is not running"], "said once");
        b.world.borrow_mut().refuses = None;
        assert_eq!(b.run(3.0, true), State::Showing(GAME));
    }

    #[test]
    fn a_picture_goes_up_once_its_frames_move_and_comes_down_a_second_after_they_stop() {
        let mut b = Bench::new();
        assert_eq!(b.run(1.0, true), State::Waiting);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(1.0, false), State::Waiting, "a picture left by a game that stands still");
        assert_eq!(b.run(0.2, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().shown.map(|p| p.handle), Some(7));
        assert_eq!(b.run(0.9, false), State::Showing(GAME));
        assert_eq!(b.run(0.2, false), State::Waiting);
        assert_eq!(b.world.borrow().shown, None);
        assert!(b.world.borrow().joined, "SteamVR stays joined for the next picture");
        assert_eq!(b.run(0.2, true), State::Showing(GAME));
    }

    #[test]
    fn a_game_that_takes_its_picture_away_has_the_screen_down_at_once() {
        let mut b = Bench::playing();
        b.world.borrow_mut().blocks.insert(GAME, Ok(Block::Empty));
        assert_eq!(b.run(0.1, true), State::Waiting);
        assert_eq!(b.world.borrow().shown, None);
    }

    #[test]
    fn the_texture_is_given_again_only_when_it_changes() {
        let mut b = Bench::playing();
        b.run(5.0, true);
        assert_eq!(b.world.borrow().shows, 1);
        b.shows(GAME, Picture { handle: 9, width: 2560, height: 720, frames: 1 });
        assert_eq!(b.run(0.1, true), State::Showing(GAME));
        let w = b.world.borrow();
        assert_eq!((w.shows, w.shown.map(|p| (p.handle, p.width))), (2, Some((9, 2560))));
    }

    #[test]
    fn a_torn_read_changes_nothing() {
        let mut b = Bench::playing();
        b.world.borrow_mut().blocks.insert(GAME, Ok(Block::Torn));
        assert_eq!(b.run(0.5, true), State::Showing(GAME));
    }

    #[test]
    fn steamvr_closing_is_left_at_once_and_joined_again_when_it_is_back() {
        let mut b = Bench::playing();
        b.world.borrow_mut().events.push_back(Event::Quit);
        b.world.borrow_mut().refuses = Some(Refused::NotRunning);
        assert_eq!(b.run(0.1, true), State::NotRunning);
        assert!(!b.world.borrow().joined && b.world.borrow().shown.is_none());
        assert!(!b.centred.load(Ordering::Relaxed), "the next SteamVR has a centre of its own");
        let joins = b.world.borrow().joins;
        assert_eq!(b.run(2.8, true), State::NotRunning);
        assert_eq!(b.world.borrow().joins, joins, "left alone while it closes");
        b.world.borrow_mut().refuses = None;
        assert_eq!(b.run(0.3, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().recenters, 2);
    }

    #[test]
    fn the_headset_is_centred_by_itself_once_and_then_only_as_the_player_asks() {
        let mut b = Bench::new();
        b.world.borrow_mut().tracked = false;
        b.shows(GAME, WIDE);
        b.run(1.0, true);
        assert_eq!(b.world.borrow().recenters, 0, "not tracked yet");
        assert!(!b.screen.take_recentred());
        b.world.borrow_mut().tracked = true;
        b.run(1.0, true);
        assert_eq!(b.world.borrow().recenters, 1);
        assert!(b.screen.take_recentred() && !b.screen.take_recentred());
        b.run(2.0, false);
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().recenters, 1, "the screen came down and went up again");
        b.screen.look(b.now, &[GAME], true);
        assert_eq!(b.world.borrow().recenters, 2);
        assert!(b.screen.take_recentred());
    }

    #[test]
    fn closing_leaves_steamvr_and_says_so() {
        let b = Bench::playing();
        let world = b.world.clone();
        b.screen.close();
        assert!(!world.borrow().joined && world.borrow().shown.is_none());
        assert_eq!(world.borrow().log.last().map(String::as_str), Some("headset: took the screen down and left SteamVR"));
    }

    #[test]
    fn a_press_with_no_screen_up_does_nothing() {
        let mut b = Bench::new();
        b.run(0.5, true);
        b.screen.look(b.now, &[GAME], true);
        assert_eq!(b.world.borrow().recenters, 0);
    }

    #[test]
    fn a_centre_moved_from_steamvr_s_own_menu_moves_the_screen_and_is_passed_on() {
        let mut b = Bench::playing();
        assert!(b.screen.take_recentred());
        let places = b.world.borrow().places;
        b.world.borrow_mut().events.push_back(Event::Recentred);
        b.run(0.1, true);
        assert_eq!(b.world.borrow().places, places + 1);
        assert!(b.screen.take_recentred());
    }

    #[test]
    fn the_screen_has_one_eye_s_shape_whichever_part_of_the_picture_steamvr_takes_it_from() {
        for (takes, aspect) in [(0.5, 1.0), (1.0, 0.5)] {
            let mut b = Bench::new();
            b.world.borrow_mut().takes = takes;
            b.shows(GAME, WIDE);
            b.run(1.0, true);
            assert_eq!(b.world.borrow().aspect, aspect);
            b.shows(GAME, Picture { handle: 8, width: 7680, height: 1080, frames: 1 });
            b.run(0.1, true);
            assert_eq!(b.world.borrow().aspect, aspect, "a 32:9 game");
            assert!(b.world.borrow().log.iter().all(|l| !l.contains("m high")), "{:?}", b.world.borrow().log);
        }
    }

    #[test]
    fn a_shape_steamvr_learns_late_is_put_right_within_a_second() {
        let mut b = Bench::playing();
        b.world.borrow_mut().takes = 1.0;
        b.run(1.0, true);
        assert_eq!(b.world.borrow().aspect, 0.5);
    }

    #[test]
    fn a_shape_that_cannot_be_put_right_is_said_once_and_the_screen_stays_up() {
        let mut b = Bench::new();
        (b.world.borrow_mut().takes, b.world.borrow_mut().ignores_aspect) = (1.0, true);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(5.0, true), State::Showing(GAME));
        let w = b.world.borrow();
        assert_eq!(w.aspect, 1.0);
        assert_eq!(w.log.iter().filter(|l| l.contains("m high")).count(), 1, "{:?}", w.log);
    }

    #[test]
    fn a_refusal_is_told_in_its_own_words_and_tried_again_without_filling_the_log() {
        let mut b = Bench::new();
        b.world.borrow_mut().show_fails = Some("InvalidTexture".into());
        b.shows(GAME, WIDE);
        assert_eq!(b.run(10.0, true), State::Failed("InvalidTexture".into()));
        assert!(!b.world.borrow().joined);
        assert_eq!(b.world.borrow().log, ["headset: joined SteamVR, and no game shows a picture for the headset", "headset: the screen is not up: InvalidTexture"]);
        b.world.borrow_mut().show_fails = None;
        assert_eq!(b.run(3.0, true), State::Showing(GAME));
        for (refused, state) in [(Refused::NotInstalled, State::NotInstalled), (Refused::Other("Hmd Not Found (108)".into()), State::Failed("Hmd Not Found (108)".into()))] {
            let mut b = Bench::new();
            b.world.borrow_mut().refuses = Some(refused);
            assert_eq!(b.run(0.1, true), state);
        }
    }

    #[test]
    fn a_picture_in_a_layout_not_known_is_said_unless_another_game_shows_one() {
        let mut b = Bench::new();
        b.world.borrow_mut().blocks.insert(GAME, Err("version 2".into()));
        assert_eq!(b.run(0.2, true), State::Failed("version 2".into()));
        assert!(b.world.borrow().joined);
        b.shows(OTHER, WIDE);
        assert_eq!(b.run(0.2, true), State::Showing(OTHER));
    }

    #[test]
    fn the_game_on_the_screen_stays_while_another_starts_and_gives_way_as_it_ends() {
        let mut b = Bench::new();
        b.shows(OTHER, WIDE);
        assert_eq!(b.run(1.0, true), State::Showing(OTHER));
        b.shows(GAME, Picture { handle: 8, ..WIDE });
        assert_eq!(b.run(1.0, true), State::Showing(OTHER));
        b.world.borrow_mut().blocks.remove(&OTHER);
        assert_eq!(b.run(0.2, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().shown.map(|p| p.handle), Some(8));
    }

    #[test]
    fn there_is_a_pose_only_while_the_screen_is_up_and_the_headset_tracked() {
        let mut b = Bench::new();
        b.run(0.5, true);
        assert_eq!(b.screen.head(), None);
        b.shows(GAME, WIDE);
        b.run(0.5, true);
        assert_eq!(b.screen.head(), Some(LEVEL));
        b.world.borrow_mut().tracked = false;
        assert_eq!(b.screen.head(), None);
    }
}
