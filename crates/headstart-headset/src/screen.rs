// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! When the screen in the headset is up and what it shows. SteamVR is behind [`SteamVr`] and
//! [`Link`], and the games' pictures behind [`Pictures`], so the rules run against made-up ones.

use std::collections::BTreeMap;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::head::{Centre, Matrix};
use crate::picture::{Block, Picture, Pictures, Unread};

/// How wide the screen is in the headset, in metres.
pub const WIDTH: f32 = 2.8;
/// How far in front of the centre it stands, in metres.
pub const DISTANCE: f32 = 2.4;

/// How long after SteamVR was not there it is asked again, and after it first refused.
const RETRY: Duration = Duration::from_secs(3);
/// Twice as long after each refusal up to this. Each time SteamVR's library is loaded again it
/// leaves a little behind.
const RETRY_REFUSED: Duration = Duration::from_secs(10);
/// A game whose frame count has stood still this long gives the screen to one whose does not. With
/// no such game it keeps the screen, however long it loads or is minimised.
const STILL: Duration = Duration::from_secs(1);
/// How often the screen's height is checked while it is up.
const SHAPE_EVERY: Duration = Duration::from_secs(1);
/// SteamVR learns a picture's size some time after it is given. It is looked at with every look
/// until then, and one not known after this long is said in the log.
const SIZE_WITHIN: Duration = Duration::from_secs(5);
/// SteamVR takes a headset that is moved for a worn one, so a nudge of the desk is enough for a
/// moment, and so is the way to the head: it is on the head once it has been worn for this long
/// in all since it was last off it.
const PUT_ON: Duration = Duration::from_secs(3);
/// A nudged headset is said to be off the head again within some ten seconds. One that has not
/// been for this long, nor was seen worn for [`PUT_ON`], is left with the centre it has: the
/// player is in the middle of the game by then.
const PUT_ON_WITHIN: Duration = Duration::from_secs(20);
/// Two looks further apart than this had SteamVR or the PC stand still between them, and count
/// for no more wear than this.
const LOOKS_APART: Duration = Duration::from_millis(500);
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
    /// SteamVR's own centre was reset or its play area changed, so where the headset is counts
    /// from somewhere else.
    Moved,
}

/// Whether somebody wears the headset, as far as SteamVR tells.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Worn {
    Yes,
    No,
    Unsure,
}

/// SteamVR while it runs, with HeadStart's screen in it. Dropping it takes the screen away and
/// leaves SteamVR.
pub trait Link {
    fn event(&mut self) -> Option<Event>;
    /// Gives the screen this picture and has it up.
    fn show(&mut self, picture: &Picture) -> Result<(), String>;
    fn hide(&mut self) -> Result<(), String>;
    /// Stands the screen here in the play area.
    fn place(&mut self, at: &Matrix) -> Result<(), String>;
    /// How big SteamVR has the picture as, in pixels. None, or an error, while it does not know.
    fn size(&mut self) -> Result<Option<(u32, u32)>, String>;
    /// How high SteamVR draws the screen, in metres, which means something once it knows the size.
    fn height(&mut self) -> Result<f32, String>;
    /// How wide a dot of the picture is drawn against its height; 1 until it is set.
    fn set_dot_aspect(&mut self, aspect: f32) -> Result<(), String>;
    /// Where the headset is in the play area, None while it is not tracked.
    fn head(&mut self) -> Option<Matrix>;
    fn worn(&mut self) -> Worn;
}

/// The centre, and the process it was taken for: another game takes one of its own.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Centred {
    pid: u32,
    centre: Centre,
    /// Taken with the headset off the head, so taken once more when it is put on.
    unworn: bool,
    /// SteamVR has moved the play area since, so taken once more as soon as the headset is tracked.
    moved: bool,
}

impl Centred {
    pub fn pid(&self) -> u32 {
        self.pid
    }
}

/// Outlives a [`Screen`], so that a game whose screen goes and comes back has the centre it had.
/// Whoever holds it clears it once that game is gone, as Windows gives a process id out again.
pub type Kept = Arc<Mutex<Option<Centred>>>;

/// What the player is told.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum State {
    NotInstalled,
    NotRunning,
    /// No game shows a picture for the headset.
    Waiting,
    /// A game does, and SteamVR has not found where the headset is yet.
    Untracked,
    /// This process's picture is on the screen.
    Showing(u32),
    /// The game has another version of HeadStart loaded, whose picture this one cannot read. Says
    /// what is different, in English.
    OtherVersion(String),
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

impl From<Unread> for State {
    fn from(unread: Unread) -> State {
        match unread {
            Unread::OtherVersion(how) => State::OtherVersion(how),
            Unread::Failed(why) => State::Failed(why),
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
            State::Untracked => "headset: a game shows a picture, and SteamVR does not track the headset yet".into(),
            State::Showing(pid) => format!("headset: the picture of process {pid} is on the screen in the headset"),
            State::OtherVersion(why) | State::Failed(why) => format!("headset: the screen is not up: {why}"),
        }
    }
}

/// A game's picture as last read, and when its frame count last moved.
#[derive(Default)]
struct Seen {
    picture: Option<Picture>,
    moved: Option<Instant>,
}

impl Seen {
    fn take(&mut self, now: Instant, block: Block) {
        match block {
            Block::Torn => {}
            Block::Empty => self.picture = None,
            Block::Picture(p) => {
                if self.picture.is_some_and(|before| before.frames != p.frames) {
                    self.moved = Some(now);
                }
                self.picture = Some(p);
            }
        }
    }

    fn moves(&self, now: Instant) -> bool {
        self.moved.is_some_and(|at| now.duration_since(at) < STILL)
    }
}

/// A picture without its frame count: which one it is.
type Which = (u32, Picture);

fn which((pid, picture): (u32, Picture)) -> Which {
    (pid, Picture { frames: 0, ..picture })
}

/// A picture SteamVR did not take: when it is given it again, and why it did not.
struct NotTaken {
    again: Instant,
    why: String,
}

struct Up {
    pid: u32,
    picture: Picture,
    since: Instant,
    /// When its shape is looked at next, None until SteamVR knows its size.
    shape_at: Option<Instant>,
}

pub struct Screen<V: SteamVr, P> {
    steamvr: V,
    pictures: P,
    link: Option<V::Link>,
    join_at: Option<Instant>,
    retry: Duration,
    /// The picture last there to show. Another one is tried at once, whatever became of this one.
    last: Option<Which>,
    not_taken: Option<NotTaken>,
    seen: BTreeMap<u32, Seen>,
    up: Option<Up>,
    kept: Kept,
    /// The centre the screen stands in front of.
    placed: Option<Centre>,
    recentred: bool,
    /// When it was last asked whether the headset is worn.
    asked_at: Option<Instant>,
    /// How long the headset has been worn since it was last off the head.
    worn_for: Duration,
    /// When it was last off the head. None again once nothing waits for it to be put on.
    off_at: Option<Instant>,
    /// The screen's height could not be put right, which is said once.
    misshapen: bool,
    /// None until the first look, so that what that finds is logged whatever it is.
    state: Option<State>,
    log: Log,
}

impl<V: SteamVr, P: Pictures> Screen<V, P> {
    pub fn new(steamvr: V, pictures: P, kept: Kept, log: Log) -> Screen<V, P> {
        Screen { steamvr, pictures, link: None, join_at: None, retry: RETRY, last: None, not_taken: None, seen: BTreeMap::new(), up: None, kept, placed: None, recentred: false, asked_at: None, worn_for: Duration::ZERO, off_at: None, misshapen: false, state: None, log }
    }

    pub fn state(&self) -> &State {
        self.state.as_ref().unwrap_or(&State::Waiting)
    }

    /// Whether a centre was taken since this was last asked.
    pub fn take_recentred(&mut self) -> bool {
        std::mem::take(&mut self.recentred)
    }

    /// Where the headset is from the centre while the screen is up.
    pub fn head(&mut self) -> Option<Matrix> {
        self.up.as_ref()?;
        let head = self.link.as_mut()?.head()?;
        Some(self.placed?.to(&head))
    }

    /// One look at the pictures of `games` and at SteamVR. `recenter` is the player's press.
    pub fn look(&mut self, now: Instant, games: &[u32], recenter: bool) {
        // Read with SteamVR gone too, so that of two games the one being played goes up as
        // SteamVR comes back.
        let live = self.live(now, games);
        let there = live.as_ref().ok().copied().flatten().map(which);
        if there.is_some() && there != self.last {
            self.last = there;
            self.retry = RETRY;
            self.not_taken = None;
            if matches!(self.state, Some(State::Failed(_))) {
                self.join_at = None;
            }
        }
        let state = match self.follow(now, live, recenter) {
            Ok(state) => state,
            Err(refused) => {
                self.leave();
                if refused == Refused::NotRunning {
                    *self.kept.lock().unwrap() = None;
                }
                if !matches!(refused, Refused::Other(_)) {
                    self.retry = RETRY;
                }
                self.join_at = Some(self.next_try(now));
                refused.into()
            }
        };
        if self.state.as_ref() != Some(&state) {
            (self.log)(&state.said());
            self.state = Some(state);
        }
    }

    /// When to try again what was just refused.
    fn next_try(&mut self, now: Instant) -> Instant {
        let at = now + self.retry;
        self.retry = (self.retry * 2).min(RETRY_REFUSED);
        at
    }

    /// Joins SteamVR where it is not joined, and has the screen show `live`.
    fn follow(&mut self, now: Instant, live: Result<Option<(u32, Picture)>, Unread>, recenter: bool) -> Result<State, Refused> {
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
                Event::Moved => {
                    if let Some(k) = self.kept.lock().unwrap().as_mut() {
                        k.moved = true;
                    }
                }
            }
        }
        let worn = link.worn();
        self.wear(now, worn);
        let (pid, picture) = match live {
            Ok(Some(live)) => live,
            Ok(None) => return self.take_down(State::Waiting),
            Err(unread) => return self.take_down(unread.into()),
        };
        let Some(centre) = self.centre(pid, recenter) else { return self.take_down(State::Untracked) };
        let link = self.link.as_mut().expect("joined above");
        if self.placed != Some(centre) {
            link.place(&centre.in_front(DISTANCE)).map_err(Refused::Other)?;
            self.placed = Some(centre);
        }
        if !self.up.as_ref().is_some_and(|up| which((up.pid, up.picture)) == which((pid, picture))) {
            if let Some(n) = self.not_taken.as_ref().filter(|n| now < n.again) {
                return Ok(State::Failed(n.why.clone()));
            }
            if let Err(why) = link.show(&picture) {
                // The one before it may still be up. A SteamVR that does not take this either
                // refuses more than the picture, and is left.
                self.up = None;
                link.hide().map_err(Refused::Other)?;
                self.not_taken = Some(NotTaken { again: self.next_try(now), why: why.clone() });
                return Ok(State::Failed(why));
            }
            self.not_taken = None;
            self.up = Some(Up { pid, picture, since: now, shape_at: None });
        }
        let up = self.up.as_mut().expect("shown just above");
        if up.shape_at.is_none_or(|at| now >= at) {
            let wrong = match link.size() {
                Ok(Some(size)) if size == (picture.width, picture.height) => {
                    up.shape_at = Some(now + SHAPE_EVERY);
                    keep_shape(link, &picture).map_err(Refused::Other)?
                }
                Err(e) if up.shape_at.is_some() => return Err(Refused::Other(e)),
                said if now.duration_since(up.since) >= SIZE_WITHIN => Some(match said {
                    Err(e) => format!("headset: SteamVR does not say how big the picture is, so its shape is left to SteamVR: {e}"),
                    Ok(size) => format!("headset: SteamVR says the picture is {size:?} big, not {:?}, so its shape is left to SteamVR", (picture.width, picture.height)),
                }),
                _ => None,
            };
            if let Some(why) = wrong.filter(|_| !self.misshapen) {
                self.misshapen = true;
                (self.log)(&why);
            }
        }
        self.retry = RETRY;
        Ok(State::Showing(pid))
    }

    /// A look at which SteamVR being unsure counts neither for the headset being worn nor against
    /// it: a worn one reads so with every pause of the head.
    fn wear(&mut self, now: Instant, worn: Worn) {
        let since = self.asked_at.replace(now).map_or(Duration::ZERO, |at| now.duration_since(at));
        let mut kept = self.kept.lock().unwrap();
        // Off the head for the Screen before this one, too.
        if worn == Worn::No || self.off_at.is_none() && kept.is_some_and(|k| k.unworn) {
            self.off_at = Some(now);
            self.worn_for = Duration::ZERO;
        }
        if worn == Worn::Yes {
            self.worn_for += since.min(LOOKS_APART);
        }
        if self.worn_for < PUT_ON && self.off_at.is_some_and(|at| now.duration_since(at) >= PUT_ON_WITHIN) {
            self.off_at = None;
            if let Some(k) = kept.as_mut() {
                k.unworn = false;
            }
        }
    }

    /// The centre for this game: the one it has, or where the headset is now where it has none,
    /// the player asks, SteamVR moved the play area, or the headset it was taken from off the head
    /// is now worn. None while it has none and the headset is not tracked.
    fn centre(&mut self, pid: u32, recenter: bool) -> Option<Centre> {
        let game = self.kept.lock().unwrap().filter(|k| k.pid == pid);
        let had = game.map(|k| k.centre);
        let on_the_head = self.worn_for >= PUT_ON;
        let put_on = on_the_head && game.is_some_and(|k| k.unworn);
        if had.is_some() && !recenter && !put_on && !game.is_some_and(|k| k.moved) {
            return had;
        }
        let Some(head) = self.link.as_mut().expect("joined before a centre is wanted").head() else {
            if recenter {
                (self.log)("headset: not recentered: SteamVR does not track the headset now");
            }
            return had;
        };
        if recenter {
            // The player's own centre is not one to better.
            self.off_at = None;
        } else if put_on {
            (self.log)("headset: recentered: it was not worn when it was first centered, and is now");
        }
        let unworn = self.off_at.is_some() && !on_the_head;
        let centre = Centre::of(&head);
        *self.kept.lock().unwrap() = Some(Centred { pid, centre, unworn, moved: false });
        self.recentred = true;
        Some(centre)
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

    fn leave(&mut self) {
        self.up = None;
        self.not_taken = None;
        self.placed = None;
        self.recentred = false;
        self.asked_at = None;
        self.worn_for = Duration::ZERO;
        self.off_at = None;
        self.link = None;
    }

    /// The picture to show: of the games that have one, one whose frames move before one that
    /// stands still, and then the one that is up. A block that does not read is said only when no
    /// other game has a picture.
    fn live(&mut self, now: Instant, games: &[u32]) -> Result<Option<(u32, Picture)>, Unread> {
        self.pictures.keep(games);
        self.seen.retain(|pid, _| games.contains(pid));
        let mut unread = None;
        let mut live = Vec::new();
        for &pid in games {
            match self.pictures.read(pid) {
                Ok(block) => {
                    let seen = self.seen.entry(pid).or_default();
                    seen.take(now, block);
                    live.extend(seen.picture.map(|p| (pid, p, seen.moves(now))));
                }
                Err(e) => unread = Some(e),
            }
        }
        let up = self.up.as_ref().map(|u| u.pid);
        match live.into_iter().min_by_key(|(pid, _, moves)| (!moves, Some(*pid) != up)) {
            Some((pid, picture, _)) => Ok(Some((pid, picture))),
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
    use crate::testing::{LEVEL, TURNED};

    const GAME: u32 = 40;
    const OTHER: u32 = 50;

    /// A SteamVR of the test's own, and what was done to it.
    #[derive(Default)]
    struct World {
        refuses: Option<Refused>,
        events: VecDeque<Event>,
        joins: usize,
        joined: bool,
        shown: Option<Picture>,
        shows: usize,
        /// Pictures given to SteamVR, taken or not.
        offers: usize,
        placed: Vec<Matrix>,
        show_fails: Option<String>,
        /// SteamVR answers nothing more: it is gone without a word.
        dead: bool,
        head: Option<Matrix>,
        worn: Option<Worn>,
        /// How much of the picture's width SteamVR takes as the screen's: a half, or all of it.
        takes: f32,
        /// What SteamVR says of the picture's size in place of what it is.
        says_size: Option<Result<Option<(u32, u32)>, String>>,
        ignores_aspect: bool,
        aspect: f32,
        kept: Kept,
        blocks: BTreeMap<u32, Result<Block, Unread>>,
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
            w.offers += 1;
            if let Some(why) = &w.show_fails {
                return Err(why.clone());
            }
            w.shown = Some(*picture);
            w.shows += 1;
            Ok(())
        }
        fn hide(&mut self) -> Result<(), String> {
            let mut w = self.0.borrow_mut();
            if w.dead {
                return Err("RequestFailed".into());
            }
            w.shown = None;
            Ok(())
        }
        fn place(&mut self, at: &Matrix) -> Result<(), String> {
            self.0.borrow_mut().placed.push(*at);
            Ok(())
        }
        fn size(&mut self) -> Result<Option<(u32, u32)>, String> {
            let w = self.0.borrow();
            w.says_size.clone().unwrap_or(Ok(w.shown.map(|p| (p.width, p.height))))
        }
        fn height(&mut self) -> Result<f32, String> {
            let w = self.0.borrow();
            let p = w.shown.expect("a height is asked only of a screen that is up");
            if w.says_size.is_some() {
                // As square as an overlay with no picture.
                return Ok(WIDTH / w.aspect);
            }
            let aspect = if w.ignores_aspect { 1.0 } else { w.aspect };
            Ok(WIDTH * p.height as f32 / (p.width as f32 * w.takes) / aspect)
        }
        fn set_dot_aspect(&mut self, aspect: f32) -> Result<(), String> {
            self.0.borrow_mut().aspect = aspect;
            Ok(())
        }
        fn head(&mut self) -> Option<Matrix> {
            // HeadStart's own threads take it too, and SteamVR may not answer.
            assert!(self.0.borrow().kept.try_lock().is_ok(), "the centre is locked while SteamVR is asked");
            self.0.borrow().head
        }
        fn worn(&mut self) -> Worn {
            self.0.borrow().worn.unwrap_or(Worn::Yes)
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
        fn read(&mut self, pid: u32) -> Result<Block, Unread> {
            self.0.borrow().blocks.get(&pid).cloned().unwrap_or(Ok(Block::Empty))
        }
        fn keep(&mut self, _pids: &[u32]) {}
    }

    /// The screen under test, the world it runs in and the time there.
    struct Bench {
        world: Rc<RefCell<World>>,
        screen: Screen<Fake, Fake>,
        kept: Kept,
        now: Instant,
    }

    const WIDE: Picture = Picture { handle: 7, width: 3840, height: 1080, frames: 1 };

    impl Bench {
        fn new() -> Bench {
            let world = Rc::new(RefCell::new(World { takes: 0.5, head: Some(LEVEL), ..World::default() }));
            let kept = world.borrow().kept.clone();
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
            let screen = Screen::new(Fake(world.clone()), Fake(world.clone()), kept.clone(), log);
            Bench { world, screen, kept, now: Instant::now() }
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

        fn head(&self, head: Option<Matrix>) {
            self.world.borrow_mut().head = head;
        }

        fn playing() -> Bench {
            let mut b = Bench::new();
            b.shows(GAME, WIDE);
            assert_eq!(b.run(1.0, true), State::Showing(GAME));
            b
        }
    }

    fn in_front_of(head: &Matrix) -> Matrix {
        Centre::of(head).in_front(DISTANCE)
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
    fn a_game_that_stands_still_keeps_its_last_picture_up_until_it_takes_it_back() {
        let mut b = Bench::new();
        assert_eq!(b.run(1.0, true), State::Waiting);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(0.1, false), State::Showing(GAME), "HeadStart started while the game loads");
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        for _ in 0..300 {
            assert_eq!(b.run(1.0, false), State::Showing(GAME));
        }
        assert_eq!((b.world.borrow().shown.map(|p| p.handle), b.world.borrow().shows), (Some(7), 1));
        assert!(b.screen.head().is_some(), "the head still moves the view of a game that loads");
        b.world.borrow_mut().blocks.insert(GAME, Ok(Block::Empty));
        assert_eq!(b.run(0.1, false), State::Waiting);
        assert_eq!(b.world.borrow().shown, None);
        assert!(b.world.borrow().joined, "SteamVR stays joined for the next picture");
        b.shows(GAME, WIDE);
        assert_eq!(b.run(0.2, true), State::Showing(GAME));
    }

    #[test]
    fn a_game_headstart_is_done_with_has_the_screen_down_at_once() {
        let mut b = Bench::playing();
        b.screen.look(b.now, &[OTHER], false);
        assert_eq!(b.screen.state(), &State::Waiting);
        assert_eq!(b.world.borrow().shown, None);
    }

    #[test]
    fn a_game_that_stands_still_gives_the_screen_to_another_only_while_that_one_moves() {
        let mut b = Bench::playing();
        b.shows(OTHER, Picture { handle: 8, ..WIDE });
        assert_eq!(b.run(5.0, false), State::Showing(GAME), "both stand still");
        let only = |b: &mut Bench, moves: u32| {
            for _ in 0..20 {
                if let Some(Ok(Block::Picture(p))) = b.world.borrow_mut().blocks.get_mut(&moves) {
                    p.frames += 1;
                }
                b.run(0.1, false);
            }
            b.screen.state().clone()
        };
        assert_eq!(only(&mut b, OTHER), State::Showing(OTHER));
        assert_eq!(b.run(30.0, false), State::Showing(OTHER));
        assert_eq!(only(&mut b, GAME), State::Showing(GAME));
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
        assert_eq!(*b.kept.lock().unwrap(), None, "the next SteamVR may count from somewhere else");
        let joins = b.world.borrow().joins;
        assert_eq!(b.run(2.8, true), State::NotRunning);
        assert_eq!(b.world.borrow().joins, joins, "left alone while it closes");
        b.world.borrow_mut().refuses = None;
        b.world.borrow_mut().head = Some(TURNED);
        assert_eq!(b.run(0.3, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
    }

    #[test]
    fn the_screen_goes_up_where_the_headset_faces_once_it_is_tracked_and_stays_there() {
        let mut b = Bench::new();
        b.head(None);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(1.0, true), State::Untracked);
        assert_eq!(b.world.borrow().shown, None, "there is nowhere to put it yet");
        b.head(Some(TURNED));
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed, [in_front_of(&TURNED)]);
        assert!(b.screen.take_recentred() && !b.screen.take_recentred());
        let from_centre = b.screen.head().map(|m| crate::head::pose(&m)).unwrap();
        assert!(from_centre.yaw.abs() < 1e-3 && from_centre.x.abs() < 1e-3, "{from_centre:?}");

        b.head(None);
        assert_eq!(b.run(1.0, true), State::Showing(GAME), "a headset lost for a moment");
        b.head(Some(LEVEL));
        b.world.borrow_mut().blocks.insert(GAME, Ok(Block::Empty));
        assert_eq!(b.run(2.0, true), State::Waiting);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed.len(), 1, "the screen came down and went up again where it was");
        assert!(!b.screen.take_recentred());
        let turned_back = b.screen.head().map(|m| crate::head::pose(&m)).unwrap();
        assert!((turned_back.yaw + 90.0).abs() < 1e-3, "{turned_back:?}");
    }

    #[test]
    fn the_player_s_press_takes_a_new_centre_and_moves_the_screen_to_it() {
        let mut b = Bench::playing();
        assert!(b.screen.take_recentred());
        b.head(Some(TURNED));
        b.screen.look(b.now, &[GAME], true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
        assert!(b.screen.take_recentred());
        b.head(None);
        b.screen.look(b.now, &[GAME], true);
        assert_eq!((b.world.borrow().placed.len(), b.screen.state()), (2, &State::Showing(GAME)), "it keeps the centre it has");
        assert!(!b.screen.take_recentred());
        assert!(b.world.borrow().log.last().unwrap().starts_with("headset: not recentered"));
    }

    #[test]
    fn a_game_keeps_its_centre_across_a_restart_and_another_game_takes_its_own() {
        let mut b = Bench::playing();
        let kept = b.kept.clone();
        b.screen.close();
        b.screen = Screen::new(Fake(b.world.clone()), Fake(b.world.clone()), kept, Box::new(|_| {}));
        b.head(Some(TURNED));
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&LEVEL)]);
        assert!(!b.screen.take_recentred());
        b.world.borrow_mut().blocks.remove(&GAME);
        b.shows(OTHER, WIDE);
        assert_eq!(b.run(1.0, true), State::Showing(OTHER));
        assert_eq!(b.world.borrow().placed.last(), Some(&in_front_of(&TURNED)));
        assert!(b.screen.take_recentred());
    }

    fn worn(b: &Bench, worn: Worn) {
        b.world.borrow_mut().worn = Some(worn);
    }

    /// The headset lies on the desk as the game starts, facing LEVEL.
    fn on_the_desk() -> Bench {
        let mut b = Bench::new();
        worn(&b, Worn::No);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(5.0, true), State::Showing(GAME));
        assert!(b.screen.take_recentred());
        b
    }

    #[test]
    fn a_headset_centred_on_the_desk_is_centred_once_more_when_it_is_put_on() {
        let mut b = on_the_desk();
        worn(&b, Worn::Yes);
        b.run(2.5, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL)], "in the hands on its way to the head");
        b.head(Some(TURNED));
        b.run(1.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
        assert!(b.screen.take_recentred());
        assert!(b.world.borrow().log.last().unwrap().starts_with("headset: recentered: it was not worn"));

        worn(&b, Worn::No);
        b.head(Some(LEVEL));
        b.run(20.0, true);
        worn(&b, Worn::Yes);
        b.run(10.0, true);
        assert_eq!(b.world.borrow().placed.len(), 2, "taken off and put on again");
        assert!(!b.screen.take_recentred());
    }

    #[test]
    fn a_headset_that_is_worn_or_does_not_tell_keeps_its_first_centre() {
        for first in [Worn::Yes, Worn::Unsure] {
            let mut b = Bench::new();
            worn(&b, first);
            b.shows(GAME, WIDE);
            b.run(1.0, true);
            b.head(Some(TURNED));
            for then in [Worn::Unsure, Worn::No, Worn::Yes, Worn::Unsure] {
                worn(&b, then);
                b.run(10.0, true);
            }
            assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL)], "{first:?}");
        }
    }

    #[test]
    fn a_nudge_of_the_desk_is_not_a_headset_put_on() {
        // SteamVR is unsure for some seconds after each before it says the headset is off.
        let nudge = |b: &mut Bench, unsure: f64| {
            worn(b, Worn::Yes);
            b.run(0.5, true);
            worn(b, Worn::Unsure);
            b.run(unsure, true);
        };
        let put_on = |b: &mut Bench| {
            worn(b, Worn::Yes);
            b.head(Some(TURNED));
            b.run(4.0, true);
            assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
        };
        let mut b = on_the_desk();
        nudge(&mut b, 3.5);
        nudge(&mut b, 10.0);
        worn(&b, Worn::No);
        b.run(10.0, true);
        assert_eq!(b.world.borrow().placed.len(), 1);
        put_on(&mut b);

        let mut b = Bench::new();
        worn(&b, Worn::No);
        b.run(1.0, true);
        nudge(&mut b, 3.5);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(1.0, true), State::Showing(GAME), "nudged just before the game started");
        put_on(&mut b);
    }

    #[test]
    fn a_headset_picked_up_only_as_the_game_starts_is_centred_again_on_the_head() {
        let mut b = Bench::new();
        worn(&b, Worn::No);
        b.head(None);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(5.0, true), State::Untracked);
        worn(&b, Worn::Yes);
        b.head(Some(LEVEL));
        assert_eq!(b.run(1.0, true), State::Showing(GAME));
        b.head(Some(TURNED));
        b.run(5.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
    }

    #[test]
    fn a_headset_put_on_waits_to_be_tracked_and_the_key_counts_as_any_centre() {
        let mut b = on_the_desk();
        worn(&b, Worn::Yes);
        b.head(None);
        b.run(5.0, true);
        assert_eq!(b.world.borrow().placed.len(), 1);
        b.head(Some(TURNED));
        b.screen.look(b.now, &[GAME], true);
        b.head(Some(LEVEL));
        b.run(5.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)], "worn as the key was pressed");
    }

    #[test]
    fn the_player_s_press_ends_the_wait_for_the_headset_to_be_put_on() {
        let mut b = on_the_desk();
        worn(&b, Worn::Yes);
        b.run(1.0, true);
        b.head(Some(TURNED));
        b.screen.look(b.now, &[GAME], true);
        b.head(Some(LEVEL));
        b.run(30.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)], "pressed a second after it was put on");

        let mut b = on_the_desk();
        b.head(Some(TURNED));
        b.screen.look(b.now, &[GAME], true);
        b.run(5.0, true);
        worn(&b, Worn::Yes);
        b.head(Some(LEVEL));
        b.run(30.0, true);
        assert_eq!(b.world.borrow().placed.len(), 2, "pressed before it was put on");
    }

    #[test]
    fn a_new_centre_soon_after_a_press_waits_for_nothing_until_the_headset_is_taken_off() {
        let mut b = on_the_desk();
        worn(&b, Worn::Yes);
        b.run(1.0, true);
        b.screen.look(b.now, &[GAME], true);
        b.world.borrow_mut().events.push_back(Event::Moved);
        b.run(0.1, true);
        assert_eq!(b.world.borrow().placed.len(), 1, "from the same place, so the screen stays");
        b.head(Some(TURNED));
        b.run(30.0, true);
        assert_eq!(b.world.borrow().placed.len(), 1);

        worn(&b, Worn::No);
        b.run(5.0, true);
        b.world.borrow_mut().blocks.remove(&GAME);
        b.shows(OTHER, WIDE);
        assert_eq!(b.run(1.0, true), State::Showing(OTHER));
        worn(&b, Worn::Yes);
        b.head(Some(LEVEL));
        b.run(4.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED), in_front_of(&LEVEL)], "another game's centre, taken with it off");
    }

    #[test]
    fn a_worn_headset_that_pauses_every_two_seconds_is_centred_as_soon_as_one_that_does_not() {
        let mut b = on_the_desk();
        b.head(Some(TURNED));
        let two_seconds = |b: &mut Bench| {
            worn(b, Worn::Yes);
            b.run(1.9, true);
            worn(b, Worn::Unsure);
            b.run(0.1, true);
        };
        two_seconds(&mut b);
        two_seconds(&mut b);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
        b.head(Some(LEVEL));
        for _ in 0..60 {
            two_seconds(&mut b);
        }
        assert_eq!(b.world.borrow().placed.len(), 2);
    }

    #[test]
    fn a_headset_steamvr_stays_unsure_of_is_not_centred_in_the_middle_of_play() {
        let mut b = on_the_desk();
        worn(&b, Worn::Unsure);
        b.head(Some(TURNED));
        b.run(1200.0, true);
        worn(&b, Worn::Yes);
        b.run(10.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL)]);
        assert!(!b.kept.lock().unwrap().unwrap().unworn);
    }

    #[test]
    fn a_stall_while_the_headset_is_picked_up_is_not_time_it_was_worn() {
        let mut b = on_the_desk();
        worn(&b, Worn::Yes);
        b.head(Some(TURNED));
        b.run(0.1, true);
        b.now += Duration::from_secs(10);
        b.run(0.1, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL)], "in the hands");
        b.run(3.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
    }

    #[test]
    fn a_reset_in_steamvr_while_the_headset_is_not_tracked_keeps_the_picture_up_and_centres_once_it_is() {
        let mut b = Bench::playing();
        b.head(None);
        b.world.borrow_mut().events.push_back(Event::Moved);
        assert_eq!(b.run(5.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL)]);
        b.head(Some(TURNED));
        b.run(0.1, true);
        b.head(Some(LEVEL));
        b.run(5.0, true);
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
    }

    #[test]
    fn a_centre_taken_on_the_desk_is_known_as_one_after_a_restart() {
        let mut b = on_the_desk();
        let kept = b.kept.clone();
        b.screen.close();
        b.screen = Screen::new(Fake(b.world.clone()), Fake(b.world.clone()), kept, Box::new(|_| {}));
        worn(&b, Worn::Yes);
        b.run(2.0, true);
        assert!(b.kept.lock().unwrap().unwrap().unworn, "in the hands");
        b.head(Some(TURNED));
        b.run(2.0, true);
        assert_eq!(b.world.borrow().placed.last(), Some(&in_front_of(&TURNED)));
        assert!(!b.kept.lock().unwrap().unwrap().unworn);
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
        assert!(b.world.borrow().placed.is_empty() && b.kept.lock().unwrap().is_none());
    }

    #[test]
    fn a_reset_in_steamvr_s_own_menu_takes_a_new_centre() {
        let mut b = Bench::playing();
        assert!(b.screen.take_recentred());
        b.world.borrow_mut().events.push_back(Event::Moved);
        b.head(Some(TURNED));
        assert_eq!(b.run(0.1, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().placed, [in_front_of(&LEVEL), in_front_of(&TURNED)]);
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
    fn a_picture_s_shape_is_set_only_once_steamvr_knows_its_size_and_then_at_the_next_look() {
        for (takes, aspect) in [(0.5, 1.0), (1.0, 0.5)] {
            for unknown in [Ok(None), Ok(Some((0, 0))), Err("InvalidTexture".to_string())] {
                let mut b = Bench::new();
                b.world.borrow_mut().takes = takes;
                b.world.borrow_mut().says_size = Some(unknown.clone());
                b.shows(GAME, WIDE);
                assert_eq!(b.run(1.5, true), State::Showing(GAME));
                assert_eq!(b.world.borrow().aspect, 1.0, "{unknown:?}");
                b.world.borrow_mut().says_size = None;
                b.run(0.1, true);
                assert_eq!(b.world.borrow().aspect, aspect, "{unknown:?}");

                // The next picture, while SteamVR still has the size of the one before it.
                b.world.borrow_mut().says_size = Some(Ok(Some((WIDE.width, WIDE.height))));
                b.shows(GAME, Picture { handle: 8, width: 7680, height: 1080, frames: 1 });
                b.run(0.5, true);
                assert_eq!(b.world.borrow().aspect, aspect, "{unknown:?}");
                b.world.borrow_mut().says_size = None;
                b.run(0.1, true);
                assert_eq!(b.world.borrow().aspect, aspect);
                assert!(b.world.borrow().log.iter().all(|l| !l.contains("m high") && !l.contains("how big")), "{:?}", b.world.borrow().log);
            }
        }
    }

    #[test]
    fn a_size_steamvr_never_says_is_told_once_in_the_log_and_the_screen_stays_up() {
        let mut b = Bench::new();
        b.world.borrow_mut().says_size = Some(Err("RequestFailed".into()));
        b.shows(GAME, WIDE);
        assert_eq!(b.run(20.0, true), State::Showing(GAME));
        let w = b.world.borrow();
        assert_eq!(w.aspect, 1.0);
        assert_eq!(w.log.iter().filter(|l| l.contains("how big")).collect::<Vec<_>>(), ["headset: SteamVR does not say how big the picture is, so its shape is left to SteamVR: RequestFailed"]);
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
    fn a_refused_picture_is_told_of_in_steamvr_s_own_words_and_tried_again_without_filling_the_log() {
        let mut b = Bench::new();
        b.world.borrow_mut().show_fails = Some("InvalidTexture".into());
        b.run(1.0, true);
        b.shows(GAME, WIDE);
        assert_eq!(b.run(10.0, true), State::Failed("InvalidTexture".into()));
        assert_eq!(b.world.borrow().offers, 3, "at once and 3 and 9 seconds after");
        b.run(100.0, true);
        assert_eq!(b.world.borrow().offers, 13, "then every ten seconds, from 19 to 109");
        assert_eq!((b.world.borrow().joins, b.world.borrow().joined), (1, true), "SteamVR stays joined");
        assert_eq!(b.world.borrow().log, ["headset: joined SteamVR, and no game shows a picture for the headset", "headset: the screen is not up: InvalidTexture"]);
        b.world.borrow_mut().show_fails = None;
        assert_eq!(b.run(10.0, true), State::Showing(GAME));
        assert_eq!(b.screen.retry, RETRY);
    }

    #[test]
    fn a_game_started_again_or_a_new_picture_is_tried_at_once_after_one_that_was_refused() {
        for restarted in [true, false] {
            let mut b = Bench::new();
            b.world.borrow_mut().show_fails = Some("InvalidTexture".into());
            b.shows(GAME, WIDE);
            assert_eq!(b.run(20.0, true), State::Failed("InvalidTexture".into()));
            b.world.borrow_mut().show_fails = None;
            if restarted {
                b.world.borrow_mut().blocks.remove(&GAME);
                b.shows(OTHER, WIDE);
            } else {
                b.shows(GAME, Picture { width: 2560, height: 720, ..WIDE });
            }
            assert_eq!(b.run(0.2, true), State::Showing(if restarted { OTHER } else { GAME }));
            assert_eq!(b.world.borrow().joins, 1);
        }
    }

    #[test]
    fn a_picture_refused_after_one_that_was_up_leaves_nothing_on_the_screen() {
        let mut b = Bench::playing();
        b.world.borrow_mut().show_fails = Some("InvalidTexture".into());
        b.shows(GAME, Picture { handle: 9, ..WIDE });
        assert_eq!(b.run(0.1, true), State::Failed("InvalidTexture".into()));
        assert_eq!(b.world.borrow().shown, None);
        assert_eq!(b.screen.head(), None);
    }

    #[test]
    fn a_steamvr_that_refuses_the_picture_and_everything_else_is_left_and_joined_again() {
        let mut b = Bench::playing();
        (b.world.borrow_mut().show_fails, b.world.borrow_mut().dead) = (Some("RequestFailed".into()), true);
        b.shows(GAME, Picture { handle: 9, ..WIDE });
        assert_eq!(b.run(0.1, true), State::Failed("RequestFailed".into()));
        assert!(!b.world.borrow().joined);
        (b.world.borrow_mut().show_fails, b.world.borrow_mut().dead) = (None, false);
        assert_eq!(b.run(3.0, true), State::Showing(GAME));
        assert_eq!(b.world.borrow().joins, 2);
    }

    #[test]
    fn a_steamvr_that_cannot_be_joined_is_tried_every_ten_seconds_at_most_and_at_once_for_a_new_picture() {
        let mut b = Bench::new();
        b.world.borrow_mut().refuses = Some(Refused::Other("Hmd Not Found (108)".into()));
        b.shows(GAME, WIDE);
        b.run(1.0, true);
        let joins = b.world.borrow().joins;
        assert_eq!(b.run(49.0, true), State::Failed("Hmd Not Found (108)".into()));
        assert_eq!(b.world.borrow().joins, joins + 6, "3, 9, 19, 29, 39 and 49 seconds after the first");
        b.world.borrow_mut().refuses = None;
        b.shows(GAME, Picture { handle: 9, ..WIDE });
        assert_eq!(b.run(0.1, true), State::Showing(GAME));
    }

    #[test]
    fn why_steamvr_is_not_joined_is_told() {
        for (refused, state) in [(Refused::NotInstalled, State::NotInstalled), (Refused::Other("Hmd Not Found (108)".into()), State::Failed("Hmd Not Found (108)".into()))] {
            let mut b = Bench::new();
            b.world.borrow_mut().refuses = Some(refused);
            assert_eq!(b.run(0.1, true), state);
        }
    }

    #[test]
    fn a_picture_in_a_layout_not_known_is_said_unless_another_game_shows_one() {
        let mut b = Bench::new();
        b.world.borrow_mut().blocks.insert(GAME, Err(Unread::OtherVersion("version 2".into())));
        assert_eq!(b.run(0.2, true), State::OtherVersion("version 2".into()));
        assert!(b.world.borrow().joined && b.world.borrow().log.contains(&"headset: the screen is not up: version 2".to_string()));
        b.world.borrow_mut().blocks.insert(GAME, Err(Unread::Failed("Access is denied. (os error 5)".into())));
        assert_eq!(b.run(0.2, true), State::Failed("Access is denied. (os error 5)".into()));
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
        b.head(None);
        assert_eq!(b.screen.head(), None);
    }
}
