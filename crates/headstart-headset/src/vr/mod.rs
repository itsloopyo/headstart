// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! VR: the player is inside the game. HeadStart holds the OpenXR session, says where the head is
//! ([`share::View`]) and shows what the game draws from that ([`share::Shared`]) as the world
//! around the player, or on a screen in front of them while the game has only a flat picture. No
//! OpenXR code is loaded into a game.

mod card;
mod gpu;
mod notice;
mod pace;
mod panel;
pub mod pose;
mod session;
pub mod size;
pub mod share;
mod stand;
mod upscale;
#[cfg(any(test, feature = "test-support"))]
pub mod testing;

#[cfg(any(test, feature = "test-support"))]
pub mod game;
#[cfg(test)]
mod tests;

use std::collections::{BTreeMap, BTreeSet};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use openxr::Entry;
use windows_sys::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_HIGHEST};

use crate::picture::{Block, Mapped, Unread};
use crate::screen::Log;
use crate::DEFAULT_TURN_AT;
use session::{Ended, RETRY};
pub use size::Resolution;

/// How wide the panel with the game's HUD is, in metres.
pub const HUD_WIDTH: f32 = 2.8;
/// How far from the centre it is, in metres: straight ahead, or where [`panel`] has it.
pub const HUD_DISTANCE: f32 = 2.0;

/// The wait after a try that failed doubles up to this.
const RETRY_FAILED: Duration = Duration::from_secs(10);

/// What is done about a runtime that calls the session visible and wants no pictures. OpenXR has it
/// do so while a menu covers everything. Virtual Desktop's also does it once its link has dropped or
/// the player has quit there, for good and with no other word: the game is seen again only in
/// another session.
#[derive(Debug, Clone, Copy)]
struct Patience {
    /// It is said after this long, so that nothing is over a mere change of what the headset shows.
    /// A headset that was not tracked meanwhile has lost its link, and the session is ended then.
    unseen: Duration,
    /// How long the session is kept if the headset was tracked all the while. A menu that closes
    /// shows the game again only in the session it covered, which asks for a long time. But a link
    /// that was back at once looks no different, and that player sees nothing until there is another
    /// session, which asks for a short one.
    covered: Duration,
    /// How long the next one is put off after that. Virtual Desktop shows a session as soon as the
    /// headset is even looked for, to a player who may have chosen to see something else. It doubles
    /// each time up to `away_most`, and starts over once a session was seen for this long.
    away: Duration,
    away_most: Duration,
    /// The session is ended once no game has had a picture for this long: it keeps whatever else the
    /// headset would show, such as the desktop, off it.
    deserted: Duration,
    /// How long the game in front may take its picture back, as for a new resolution, before another is shown. Less than
    /// `deserted`, which would end the session first.
    between: Duration,
    /// How long the player has to read what is said of a game that has no picture. After that the
    /// headset is theirs again, as they may need their desktop in it to do something about it.
    notice: Duration,
    /// How long the headset is looked for and held only to say it, if nobody wears one.
    unread: Duration,
    /// A runtime that has not come back from one call for this long is said not to answer.
    answers: Duration,
}

const PATIENCE: Patience = Patience {
    unseen: Duration::from_secs(5),
    covered: Duration::from_secs(30),
    away: Duration::from_secs(60),
    away_most: Duration::from_secs(600),
    deserted: Duration::from_secs(10),
    between: Duration::from_secs(5),
    notice: Duration::from_secs(20),
    unread: Duration::from_secs(60),
    answers: Duration::from_secs(5),
};

/// How often the thread looks whether it is to stop while it waits for anything else.
const LOOK_EVERY: Duration = Duration::from_millis(100);
/// How often [`Vr::wait`] looks whether the thread has ended.
const ENDED_EVERY: Duration = Duration::from_millis(5);

/// What the player is told.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum State {
    /// Looking for the runtime and the headset.
    Starting,
    /// No program on this PC is set up as its OpenXR runtime.
    NoRuntime,
    /// The runtime finds no headset.
    NoHeadset,
    /// The headset is not worn, or shows something else.
    Resting,
    /// The runtime has not come back from a call for some seconds.
    NotAnswering,
    /// The runtime calls the session visible and has wanted no pictures for some seconds: the link
    /// to the headset dropped, the player quit in the headset, or a menu covers everything. Another
    /// session is tried if it goes on.
    Unseen,
    /// No game has a picture for the headset. The runtime is asked for nothing meanwhile, unless there is
    /// something to say of one that will have none ([`Vr::notices`]).
    Waiting,
    /// A game does, and the headset has not been tracked yet.
    Untracked,
    /// The player is inside this process's picture.
    Inside(u32),
    /// This process's flat picture is on the screen in front of the player: a menu of a game that
    /// goes by the headset, and by no head tracker.
    Flat(u32),
    /// The picture of a game that cannot have the player inside it is on that screen. Its view goes
    /// by a head tracker.
    OnScreen(u32),
    /// This process has no picture for the headset, which says so.
    NoPicture(u32),
    /// The player closed HeadStart in the headset's own menu while a game was in it. It comes back for
    /// the next game.
    Closed,
    /// The runtime, the headset or the graphics card went away, and is looked for again. Says how,
    /// in English.
    Lost(String),
    /// The game has another version of HeadStart loaded, whose picture this one cannot read. Says
    /// what is different, in English.
    OtherVersion(String),
    /// Why there is nothing to see, in English.
    Failed(String),
}

impl State {
    fn unread(e: Unread) -> State {
        match e {
            Unread::OtherVersion(how) => State::OtherVersion(how),
            Unread::Failed(why) => State::Failed(why),
        }
    }

    fn said(&self) -> String {
        match self {
            State::Starting => "vr: looking for the headset".into(),
            State::NoRuntime => "vr: no program is set up as this PC's OpenXR runtime".into(),
            State::NoHeadset => "vr: the OpenXR runtime finds no headset".into(),
            State::Resting => "vr: the headset is not worn, or shows something else".into(),
            State::NotAnswering => "vr: the OpenXR runtime does not answer".into(),
            State::Unseen => "vr: nothing of HeadStart's is seen in the headset: its link to this PC dropped, the player quit there, or a menu covers it".into(),
            State::Waiting => "vr: no game has a picture for the headset".into(),
            State::Untracked => "vr: a game has a picture, and the headset is not tracked yet".into(),
            State::Inside(pid) => format!("vr: the player is inside the picture of process {pid}"),
            State::Flat(pid) => format!("vr: the flat picture of process {pid} is on the screen in the headset"),
            State::OnScreen(pid) => format!("vr: the picture of process {pid} is on the screen in the headset, as the game does not have the player inside it"),
            State::NoPicture(pid) => format!("vr: process {pid} has no picture for the headset, which says so"),
            State::Closed => "vr: closed in the headset's own menu, until another game starts".into(),
            State::Lost(why) => format!("vr: the session was lost, and is tried again: {why}"),
            State::OtherVersion(why) | State::Failed(why) => format!("vr: nothing is shown: {why}"),
        }
    }
}

/// The OpenXR runtime that is set up on this PC, through Khronos' loader. The loader reads which
/// one that is each time.
pub fn installed() -> openxr::Result<Entry> {
    Entry::linked(&())
}

/// Which games the player has been told of in the headset ([`Vr::notices`]). It outlasts a [`Vr`], so
/// that nobody is told twice of a game that was left out of the list for a while.
#[derive(Debug, Clone, Default)]
pub struct Told(Arc<Mutex<BTreeMap<u32, Telling>>>);

#[derive(Debug)]
struct Telling {
    /// Since when there is something to tell.
    due: Instant,
    /// Since when it has been in the headset.
    seen: Option<Instant>,
    done: bool,
}

impl Told {
    /// Forgets the games `keep` says no to.
    pub fn retain(&self, keep: impl Fn(u32) -> bool) {
        self.0.lock().unwrap().retain(|pid, _| keep(*pid));
    }

    /// The headset is looked for once more to say what nobody has seen.
    pub fn look_again(&self) {
        self.0.lock().unwrap().retain(|_, t| t.seen.is_some() || t.done);
    }

    /// This game is not told of any more.
    pub fn done(&self, pid: u32) {
        self.of(pid, |t| t.done = true);
    }

    fn of<T>(&self, pid: u32, f: impl FnOnce(&mut Telling) -> T) -> T {
        f(self.0.lock().unwrap().entry(pid).or_insert_with(|| Telling { due: Instant::now(), seen: None, done: false }))
    }

    fn is_due(&self, pid: u32, patience: &Patience) -> bool {
        self.of(pid, |t| {
            !t.done
                && match t.seen {
                    Some(at) => at.elapsed() < patience.notice,
                    None => t.due.elapsed() < patience.unread,
                }
        })
    }

    fn seen(&self, pid: u32) {
        self.of(pid, |t| t.seen = t.seen.or_else(|| Some(Instant::now())));
    }
}

struct Shared {
    games: Mutex<Vec<u32>>,
    /// The one of them that was last the window the player is in.
    front: Mutex<Option<u32>>,
    /// What the player is told in the headset of each game that has not had a picture.
    notices: Mutex<(BTreeMap<u32, String>, Told)>,
    /// And the games that [`Resolution::Automatic`] is not for.
    resolution: Mutex<(Resolution, Vec<u32>)>,
    /// In degrees.
    turn_at: Mutex<u32>,
    /// In centimetres, and the games that it is not for.
    raise: Mutex<(u8, Vec<u32>)>,
    state: Mutex<State>,
    /// When the thread last came back from the runtime, None while it has no session.
    back: Mutex<Option<Instant>>,
    stop: AtomicBool,
}

/// The thread that holds the OpenXR session. Stopping or dropping it has the thread end the session
/// and let go of the runtime, and does not wait: the runtime may not answer. A program has one
/// OpenXR session at a time, so another is started only once [`Vr::ended`] says this one is done.
pub struct Vr {
    shared: Arc<Shared>,
    answers: Duration,
    thread: Option<JoinHandle<()>>,
}

impl Vr {
    /// Looks for a headset through `runtime`, for a picture from `games`. `runtime` is
    /// [`installed`], and is asked again at each try.
    pub fn start(runtime: impl FnMut() -> openxr::Result<Entry> + Send + 'static, games: Vec<u32>, log: Log) -> std::io::Result<Vr> {
        Vr::with(PATIENCE, card::windows, runtime, games, log)
    }

    fn with(patience: Patience, counters: card::Open, runtime: impl FnMut() -> openxr::Result<Entry> + Send + 'static, games: Vec<u32>, log: Log) -> std::io::Result<Vr> {
        let shared = Arc::new(Shared { games: Mutex::new(games), front: Mutex::new(None), notices: Mutex::default(), resolution: Mutex::new((Resolution::Percent(size::FULL), Vec::new())), turn_at: Mutex::new(DEFAULT_TURN_AT), raise: Mutex::default(), state: Mutex::new(State::Waiting), back: Mutex::new(None), stop: AtomicBool::new(false) });
        let thread = {
            let shared = shared.clone();
            std::thread::Builder::new().name("vr".into()).spawn(move || {
                // It is asleep for nearly all of the headset's frame, and has to be on time after that beside a game that
                // keeps every core busy.
                // SAFETY: this thread's own handle.
                if unsafe { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) } == 0 {
                    log(&format!("vr: its thread has no priority over the game's: {}", std::io::Error::last_os_error()));
                }
                run(&mut Keeper::new(shared, log, patience, counters), runtime);
            })?
        };
        Ok(Vr { shared, answers: patience.answers, thread: Some(thread) })
    }

    /// The games whose pictures may be shown, and which are told where the head is.
    pub fn games(&self, games: Vec<u32>) {
        *self.shared.games.lock().unwrap() = games;
    }

    /// The process whose window the player is in. Where that is one of the games, it alone is told where the head is and shown,
    /// until another of them is, it hangs or it has no picture. With none said of them yet, each is told, and the first with a picture is shown.
    pub fn front(&self, pid: u32) {
        if self.shared.games.lock().unwrap().contains(&pid) {
            *self.shared.front.lock().unwrap() = Some(pid);
        }
    }

    /// How large the games are to draw each eye. All of what the headset asks for until this is said.
    /// Automatic leaves the games in `full_size` at that, from now on and for as long as each runs.
    pub fn draw_at(&self, resolution: Resolution, full_size: Vec<u32>) {
        if let Resolution::Percent(percent) = resolution {
            assert!((size::LEAST..=size::FULL).contains(&percent), "{percent}%");
        }
        *self.shared.resolution.lock().unwrap() = (resolution, full_size);
    }

    /// How many degrees the player's aim goes to either side of straight ahead before the view turns with
    /// it. [`DEFAULT_TURN_AT`] until this is said. A game keeps it 15 degrees inside what the headset shows.
    pub fn turn_at(&self, degrees: u32) {
        *self.shared.turn_at.lock().unwrap() = degrees;
    }

    /// How many centimetres above their own height the player looks from, but in the games in `seated`, from now on and
    /// for as long as each runs. None until this is said, and a game that is shown goes to it in a third of a second. What is drawn is seen from there, and the headset's own pictures stay where they are.
    pub fn raise(&self, cm: u8, seated: Vec<u32>) {
        *self.shared.raise.lock().unwrap() = (cm, seated);
    }

    /// What to tell the player, in their language, of each game that will have no picture, or none any
    /// more for now. It is in the headset for a while, once for each game that is not in `told`.
    pub fn notices(&self, notices: BTreeMap<u32, String>, told: &Told) {
        *self.shared.notices.lock().unwrap() = (notices, told.clone());
    }

    pub fn state(&self) -> State {
        if self.shared.back.lock().unwrap().is_some_and(|at| at.elapsed() >= self.answers) {
            return State::NotAnswering;
        }
        self.shared.state.lock().unwrap().clone()
    }

    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Release);
        if let Some(t) = &self.thread {
            t.thread().unpark();
        }
    }

    /// The thread is done, and the runtime let go of.
    pub fn ended(&mut self) -> bool {
        if self.thread.as_ref().is_some_and(|t| !t.is_finished()) {
            return false;
        }
        if let Some(t) = self.thread.take() {
            t.join().expect("the VR thread panicked");
        }
        true
    }

    /// Waits until it has ended, for as long as `most`. False if it has not by then.
    pub fn wait(&mut self, most: Duration) -> bool {
        let until = Instant::now() + most;
        while !self.ended() {
            if Instant::now() >= until {
                return false;
            }
            std::thread::sleep(ENDED_EVERY);
        }
        true
    }
}

impl Drop for Vr {
    fn drop(&mut self) {
        self.stop();
    }
}

/// What the thread keeps from one session to the next.
struct Keeper {
    shared: Arc<Shared>,
    log: Log,
    patience: Patience,
    counters: card::Open,
    /// The lines that are said once.
    said: BTreeSet<String>,
    /// The last [`share::View`]'s.
    id: u64,
    mapped: Mapped,
    /// When a game last had a picture.
    pictured: Option<Instant>,
    /// The games that have had one, or whose pictures are another version's.
    had: BTreeSet<u32>,
    /// How large each game is asked to draw, for as long as it runs: a session that is lost, or a game that is left out of the list
    /// for a moment, does not have that start over.
    asked: BTreeMap<u32, session::Asked>,
    /// A game in front that has shown nothing new for long, and the frame count it stands at. Another may be shown until that
    /// goes on.
    hung: Option<(u32, u64)>,
    /// The game in front that last had a picture, and when.
    fronted: Option<(u32, Instant)>,
}

impl Keeper {
    fn new(shared: Arc<Shared>, log: Log, patience: Patience, counters: card::Open) -> Keeper {
        // A game may still draw from a view that an earlier HeadStart gave it, which must not pass
        // for one of these. Fewer than a thousand are given a second, so the clock is ahead of them.
        let since = SystemTime::now().duration_since(UNIX_EPOCH).expect("the clock is past 1970");
        Keeper { shared, log, patience, counters, said: BTreeSet::new(), id: since.as_millis() as u64, mapped: Mapped::default(), pictured: None, had: BTreeSet::new(), asked: BTreeMap::new(), hung: None, fronted: None }
    }

    fn next_id(&mut self) -> u64 {
        self.id += 1;
        self.id
    }

    fn log(&self, line: &str) {
        (self.log)(line);
    }

    fn once(&mut self, line: String) {
        if !self.said.contains(&line) {
            self.log(&line);
            self.said.insert(line);
        }
    }

    fn tell(&self, state: State) {
        let mut told = self.shared.state.lock().unwrap();
        if *told != state {
            self.log(&state.said());
            *told = state;
        }
    }

    fn stopping(&self) -> bool {
        self.shared.stop.load(Ordering::Acquire)
    }

    /// Waits, and answers false if it is to stop.
    fn pause(&self, long: Duration) -> bool {
        let until = Instant::now() + long;
        while !self.stopping() {
            match until.checked_duration_since(Instant::now()) {
                Some(left) => std::thread::park_timeout(left),
                None => return true,
            }
        }
        false
    }

    fn back(&self, at: Option<Instant>) {
        *self.shared.back.lock().unwrap() = at;
    }

    /// Whether no game has had a picture for long, and what to say of that.
    fn deserted(&mut self) -> Option<State> {
        let games = self.asked();
        self.mapped.keep_only(&games);
        self.had.retain(|pid| games.contains(pid));
        let mut nothing = State::Waiting;
        for pid in games {
            match self.mapped.read_as(pid, share::parse) {
                Ok(Block::Empty) => {
                    if self.shared.notices.lock().unwrap().0.contains_key(&pid) {
                        self.had.remove(&pid);
                    }
                }
                Ok(Block::Torn | Block::Picture(_)) => {
                    self.pictured = Some(Instant::now());
                    self.had.insert(pid);
                }
                Err(e) => {
                    nothing = State::unread(e);
                    self.had.insert(pid);
                }
            }
        }
        let deserted = self.pictured.is_none_or(|at| at.elapsed() >= self.patience.deserted);
        (deserted && self.notice().is_none()).then_some(nothing)
    }

    /// The game the player is still to be told of, and what.
    fn notice(&mut self) -> Option<(u32, String)> {
        let games = self.asked();
        let (notices, told) = &*self.shared.notices.lock().unwrap();
        let text = |pid| notices.get(&pid).filter(|_| !self.had.contains(&pid) && told.is_due(pid, &self.patience));
        games.into_iter().find_map(|pid| Some((pid, text(pid)?.clone())))
    }

    /// The headset has what is to be said of this game.
    fn seen(&self, pid: u32) {
        self.shared.notices.lock().unwrap().1.seen(pid);
    }

    /// No game has had anything in the headset, and what was said of them has been.
    fn only_told(&mut self) -> bool {
        let games = self.asked();
        if games.iter().any(|pid| self.had.contains(pid)) {
            return false;
        }
        let (notices, told) = &*self.shared.notices.lock().unwrap();
        games.iter().filter(|pid| notices.contains_key(pid)).for_each(|pid| told.done(*pid));
        true
    }

    fn resolution(&self) -> (Resolution, Vec<u32>) {
        self.shared.resolution.lock().unwrap().clone()
    }

    fn turn_at(&self) -> f32 {
        (*self.shared.turn_at.lock().unwrap() as f32).to_radians()
    }

    fn raise(&self) -> (u8, Vec<u32>) {
        self.shared.raise.lock().unwrap().clone()
    }

    /// The game in front alone, while it has a picture and goes on, or else all of them.
    fn asked(&mut self) -> Vec<u32> {
        let games = self.shared.games.lock().unwrap().clone();
        let front = self.shared.front.lock().unwrap().filter(|pid| games.contains(pid));
        let Some(front) = front else { return games };
        match self.mapped.read_as(front, share::parse) {
            Ok(Block::Picture(shared)) if self.hung == Some((front, shared.both.frames)) => {
                self.fronted = None;
                games
            }
            Ok(Block::Picture(_) | Block::Torn) => {
                self.fronted = Some((front, Instant::now()));
                vec![front]
            }
            Ok(Block::Empty) if self.fronted.is_some_and(|(pid, at)| pid == front && at.elapsed() < self.patience.between) && crate::picture::runs(front) => vec![front],
            Ok(Block::Empty) | Err(_) => games,
        }
    }

    /// Waits until a game starts that is not there now, for no longer than `most`.
    fn another_game(&self, most: Option<Duration>) {
        let until = most.map(|m| Instant::now() + m);
        let games = || self.shared.games.lock().unwrap().clone();
        let mut before = games();
        while self.pause(LOOK_EVERY) {
            let now = games();
            if now.iter().any(|pid| !before.contains(pid)) || until.is_some_and(|u| Instant::now() >= u) {
                return;
            }
            before = now;
        }
    }
}

fn run(keeper: &mut Keeper, mut runtime: impl FnMut() -> openxr::Result<Entry>) {
    let patience = keeper.patience;
    let (mut wait, mut away) = (RETRY, patience.away);
    let mut idle = true;
    while !keeper.stopping() {
        while let Some(nothing) = keeper.deserted() {
            idle = true;
            keeper.tell(nothing);
            if !keeper.pause(LOOK_EVERY) {
                return;
            }
        }
        if std::mem::take(&mut idle) {
            keeper.tell(State::Starting);
        }
        let mut seen = Duration::ZERO;
        let why = match runtime() {
            Ok(entry) => session::visit(keeper, entry, &mut seen),
            Err(e) => session::ended("loading the OpenXR runtime")(e),
        };
        keeper.back(None);
        if !seen.is_zero() {
            wait = RETRY;
        }
        if seen >= patience.away {
            away = patience.away;
        }
        let state = match why {
            Ended::Stopped => return,
            Ended::Deserted => {
                keeper.log("vr: no game has a picture for the headset any more, so the session is ended");
                continue;
            }
            Ended::Closed if keeper.only_told() => {
                keeper.log("vr: the player closed the message in the headset's own menu");
                continue;
            }
            Ended::Closed => {
                keeper.tell(State::Closed);
                keeper.another_game(None);
                keeper.tell(State::Starting);
                continue;
            }
            Ended::Unseen { tracked: true } => {
                keeper.log(&format!("vr: the session is ended, and another is tried in {} s or with the next game", away.as_secs()));
                keeper.another_game(Some(away));
                away = (away * 2).min(patience.away_most);
                continue;
            }
            Ended::Unseen { tracked: false } => {
                keeper.log(&format!("vr: the session is ended, and another is tried in {} s", wait.as_secs()));
                State::Unseen
            }
            Ended::NoRuntime => State::NoRuntime,
            Ended::NoHeadset => State::NoHeadset,
            Ended::Lost(why) => State::Lost(why),
            Ended::Failed(why) => State::Failed(why),
        };
        keeper.tell(state);
        keeper.pause(wait);
        wait = (wait * 2).min(RETRY_FAILED);
    }
}
