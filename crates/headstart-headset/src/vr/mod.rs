// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! VR: the player is inside the game. HeadStart holds the OpenXR session, says where the head is
//! ([`share::View`]) and shows what the game draws from that ([`share::Shared`]) as the world
//! around the player, or on a screen in front of them while the game has only a flat picture. No
//! OpenXR code is loaded into a game.

mod gpu;
mod notice;
mod panel;
pub mod pose;
mod session;
pub mod share;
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

use crate::picture::{Block, Mapped, Unread};
use crate::screen::Log;
use session::{Ended, RETRY};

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
    notice: Duration::from_secs(20),
    unread: Duration::from_secs(300),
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
    /// No game has a picture for the headset. The runtime is not asked for anything before one has.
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
    /// The player closed HeadStart in the headset's own menu. It comes back for the next game.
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

struct Shared {
    games: Mutex<Vec<u32>>,
    /// What the player is told in the headset of each game that has not had a picture.
    notices: Mutex<BTreeMap<u32, String>>,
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
        Vr::with(PATIENCE, runtime, games, log)
    }

    fn with(patience: Patience, runtime: impl FnMut() -> openxr::Result<Entry> + Send + 'static, games: Vec<u32>, log: Log) -> std::io::Result<Vr> {
        let shared = Arc::new(Shared { games: Mutex::new(games), notices: Mutex::default(), state: Mutex::new(State::Waiting), back: Mutex::new(None), stop: AtomicBool::new(false) });
        let thread = {
            let shared = shared.clone();
            std::thread::Builder::new().name("vr".into()).spawn(move || run(&mut Keeper::new(shared, log, patience), runtime))?
        };
        Ok(Vr { shared, answers: patience.answers, thread: Some(thread) })
    }

    /// The games whose pictures may be shown, and which are told where the head is.
    pub fn games(&self, games: Vec<u32>) {
        *self.shared.games.lock().unwrap() = games;
    }

    /// What to tell the player, in their language, of each game that has not had a picture and may
    /// never have one. It is in the headset for a while, and only until the game does have one.
    pub fn notices(&self, notices: BTreeMap<u32, String>) {
        *self.shared.notices.lock().unwrap() = notices;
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
    /// The lines that are said once.
    said: BTreeSet<String>,
    /// The last [`share::View`]'s.
    id: u64,
    mapped: Mapped,
    /// When a game last had a picture.
    pictured: Option<Instant>,
    /// The games that have had one, or whose pictures are another version's.
    had: BTreeSet<u32>,
    /// Since when there is something to tell the player of a game.
    due: BTreeMap<u32, Instant>,
    /// Since when the player has been told of a game that has not.
    noticed: BTreeMap<u32, Instant>,
}

impl Keeper {
    fn new(shared: Arc<Shared>, log: Log, patience: Patience) -> Keeper {
        // A game may still draw from a view that an earlier HeadStart gave it, which must not pass
        // for one of these. Fewer than a thousand are given a second, so the clock is ahead of them.
        let since = SystemTime::now().duration_since(UNIX_EPOCH).expect("the clock is past 1970");
        Keeper { shared, log, patience, said: BTreeSet::new(), id: since.as_millis() as u64, mapped: Mapped::default(), pictured: None, had: BTreeSet::new(), due: BTreeMap::new(), noticed: BTreeMap::new() }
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
        self.noticed.retain(|pid, _| games.contains(pid));
        self.due.retain(|pid, _| games.contains(pid));
        for &pid in self.shared.notices.lock().unwrap().keys().filter(|pid| games.contains(pid)) {
            self.due.entry(pid).or_insert_with(Instant::now);
        }
        let mut nothing = State::Waiting;
        for pid in games {
            match self.mapped.read_as(pid, share::parse) {
                Ok(Block::Empty) => {}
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
    fn notice(&self) -> Option<(u32, String)> {
        let notices = self.shared.notices.lock().unwrap();
        let due = |pid: &u32| {
            !self.had.contains(pid)
                && match self.noticed.get(pid) {
                    Some(since) => since.elapsed() < self.patience.notice,
                    None => self.due.get(pid).is_some_and(|since| since.elapsed() < self.patience.unread),
                }
        };
        self.asked().into_iter().filter(due).find_map(|pid| Some((pid, notices.get(&pid)?.clone())))
    }

    fn asked(&self) -> Vec<u32> {
        self.shared.games.lock().unwrap().clone()
    }

    /// Waits until a game starts that is not there now, for no longer than `most`.
    fn another_game(&self, most: Option<Duration>) {
        let until = most.map(|m| Instant::now() + m);
        let mut before = self.asked();
        while self.pause(LOOK_EVERY) {
            let now = self.asked();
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
        keeper.tell(match why {
            Ended::Stopped => return,
            Ended::Deserted => {
                keeper.log("vr: no game has a picture for the headset any more, so the session is ended");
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
        });
        keeper.pause(wait);
        wait = (wait * 2).min(RETRY_FAILED);
    }
}
