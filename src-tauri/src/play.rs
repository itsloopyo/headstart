// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Play turns head tracking on in the game it started, Auto head tracking on or off (owner,
//! 2026-11-05). Headstart remembers the game's profile, looks each second for a window whose
//! process that profile names and a backend claims, loads into it once as Turn on does,
//! then forgets it. A launcher that starts first (Ubisoft Connect, the EA app, the Rockstar
//! launcher) is never the profile's game, so the watch waits past it. A start Play makes
//! without head tracking is watched too, only to tell when the game came up.
//!
//! The Games page says the game is starting while its watch waits. A game with no process
//! within `START_WAIT` of Play (for a game picked by its folder or Java main class, none a
//! backend claims) is said not to have started, and the page offers Play again.
//! The watch goes on: a game that comes up later takes the line away and is still turned on,
//! until `GIVE_UP`.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use headstart_core::catalog::CatalogGame;
use headstart_core::locale::Msg;
use headstart_core::manifest::glob;
use headstart_core::msg;
use headstart_core::profiled::refused_by_profile;
use serde::Serialize;

/// How long after Play Headstart waits for any process of the game before it says the game did
/// not start. A store runs the game's executable within seconds when nothing stands in the
/// way; a start with no process after this is held up in the store: cancelled there, a launch
/// option or another dialog waiting on the player, or a download. The watch outlives it, so
/// a start that was only held up is still found.
const START_WAIT: Duration = Duration::from_secs(60);

/// How long after Play Headstart waits for the game to come up. Counted from the click, so it
/// covers a launcher's own update and sign-in.
const GIVE_UP: Duration = Duration::from_secs(10 * 60);

/// How soon a process found not to be the game yet is looked at again: its engine or the
/// thing its profile is picked by can show only after its window does.
const LOOK_AGAIN: Duration = Duration::from_secs(5);
/// How long after Play found its game a process of that game still counts as Play's start: a
/// game may hand over to a second process of itself (a relaunch through its store) as it starts.
const HANDOVER: Duration = Duration::from_secs(60);
/// How far off `process::age` may be.
const AGE_SLACK: Duration = Duration::from_secs(2);

/// One game Play started, waited for.
#[derive(Debug, Clone)]
pub struct Watch {
    pub name: String,
    /// Turn head tracking on in the game once it comes up. Without, the watch only tells the
    /// Games page when the game started.
    attach: bool,
    /// The executables whose windows are looked at, as the profile's patterns: the profile's,
    /// or the Java launchers for a game picked by its main class. Empty when the profile names
    /// no executable (a Source mod picked by its folder), so every window is looked at.
    exes: Vec<String>,
    /// The profile's own executables: any process of one, window or not, is the game started.
    /// Empty for a game picked by its main class or its folder, which shows it started only
    /// once a backend claims it.
    own_exes: Vec<String>,
    /// The profile's file (`profile_key`), which is what tells this game from any other.
    profile: PathBuf,
    /// The player accepted the PunkBuster warning for this start.
    accepted_warning: bool,
    /// For a game whose profile warns about online play, the player's answer to that warning,
    /// asked before Play started it: true for Start with head tracking. It stands for the run
    /// Play started, so the game is not asked about again in front of it (`online::consent`).
    online: Option<bool>,
    /// Play started it from its package's dev build tile, so it loads that build.
    dev_build: bool,
    since: Instant,
    /// A process of the game has run since Play.
    came_up: bool,
    /// The page says the game did not start, and it has not come up since.
    late: bool,
    /// Processes found not to be the game, with their executable name and when.
    not_it: BTreeMap<u32, (String, Instant)>,
    /// The last process that could not be read, for the line when Headstart gives up.
    last_problem: Option<String>,
    /// Tells this watch from a later Play of the same game.
    generation: u64,
}

/// `<backend>/profiles/<file>`, the end of a profile's path: the same for the same game's profile
/// in another set of backends, which one may take the place of while the game starts (content.rs).
fn profile_key(profile: &Path) -> PathBuf {
    let parts: Vec<_> = profile.components().collect();
    parts[parts.len().saturating_sub(3)..].iter().collect()
}

/// The watch for Play's start of `game`. With `attach`, the start turns head tracking on: a
/// game whose profile names PunkBuster only when the player accepted its warning, and one
/// whose profile names Easy Anti-Cheat or BattlEye with no start without it never, and a
/// pre-release game only when `prerelease_shown`, and one whose profile warns about online play
/// only when the player accepted that warning (`accepted_online`).
pub fn watch_for(game: &CatalogGame, attach: bool, (accepted_warning, accepted_online): (bool, bool), prerelease_shown: bool, now: Instant) -> Result<Watch, Msg> {
    if attach {
        if let (Some(why), false) = (&game.prerelease, prerelease_shown) {
            return Err(headstart_core::profiled::parked_note(why));
        }
        if let (Some(ac), None) = (game.refused_anticheat, &game.no_anticheat) {
            return Err(refused_by_profile(ac));
        }
        if let Some(ac) = game.manual_anticheat {
            if !accepted_warning {
                return Err(msg!("play.accept_warning", anticheat = ac, game = &game.name));
            }
        }
        if game.online_warning.is_some() && !accepted_online {
            return Err(msg!("play.accept_online", game = &game.name));
        }
    }
    let (exes, own_exes) = if game.java_mains.is_empty() {
        (game.exes.clone(), game.exes.clone())
    } else {
        (vec!["java.exe".to_string(), "javaw.exe".to_string()], Vec::new())
    };
    Ok(Watch {
        name: game.name.clone(),
        attach,
        exes,
        own_exes,
        profile: profile_key(&game.path),
        accepted_warning,
        online: game.online_warning.as_ref().map(|_| attach),
        dev_build: game.dev_build,
        since: now,
        came_up: false,
        late: false,
        not_it: BTreeMap::new(),
        last_problem: None,
        generation: 0,
    })
}

impl Watch {
    /// The watch counted from `now`, for a start made some time after the watch was.
    pub fn since(mut self, now: Instant) -> Watch {
        self.since = now;
        self
    }
}

/// A start Play could not turn head tracking on in, or that did not start, for the Games page.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Failed {
    pub key: String,
    pub name: String,
    pub message: Msg,
}

/// What came of Play, for the Games page.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct View {
    /// The games Play started that are still on their way, by "<backend>/<game name>".
    pub starting: Vec<String>,
    pub failed: Vec<Failed>,
}

/// What a running process is to Headstart, as far as a watch asks.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Claimed {
    /// The profile that names it, when a backend claims it and a profile names it.
    pub profile: Option<PathBuf>,
    /// One of Headstart's backends is loaded in it.
    pub loaded: bool,
}

/// The running system, as the watch sees it.
pub trait World {
    /// Each process with a window: its id and executable file name (`Game.exe`).
    fn windowed(&self) -> Result<Vec<(u32, String)>, String>;
    /// Every process, window or not: its id and executable file name.
    fn running(&self) -> Result<Vec<(u32, String)>, String>;
    fn claimed(&self, pid: u32) -> Result<Claimed, String>;
    /// Turns head tracking on in `pid` as Turn on does, with its package's dev build when
    /// `dev_build`.
    fn turn_on(&self, pid: u32, accepted_warning: bool, dev_build: bool) -> Result<TurnedOn, Msg>;
    /// Puts what Play did on the game's page.
    fn note(&self, pid: u32, note: Msg);
    /// The game `name` in `pid` was started without head tracking: nothing loads into it or asks
    /// about it in front of it in this run.
    fn started_without(&self, pid: u32, name: &str);
}

/// What came of turning a game on.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TurnedOn {
    On,
    /// Not on yet, and turned on once its package is in or the player clicks OK on the online
    /// warning; why.
    Waiting(Msg),
}

#[derive(Default)]
pub struct Plays {
    watches: BTreeMap<String, Watch>,
    /// The games Play found lately, by profile: when, and the answer to the online warning
    /// the watch held (`Watch::online`).
    found: BTreeMap<PathBuf, (Instant, Option<bool>)>,
    failed: BTreeMap<String, Failed>,
    generations: u64,
    /// The listing fault last logged, so one that stays is logged once and not at every look.
    listing_fault: Option<String>,
}

/// `line` for the log unless it is the listing fault already logged.
fn listing_fault(plays: &parking_lot::Mutex<Plays>, line: String) -> Option<String> {
    let mut p = plays.lock();
    (p.listing_fault.as_deref() != Some(line.as_str())).then(|| {
        p.listing_fault = Some(line.clone());
        line
    })
}

impl Plays {
    /// Remembers a Play start, in place of any earlier one of the same game.
    pub fn watch(&mut self, key: String, mut watch: Watch) {
        self.generations += 1;
        watch.generation = self.generations;
        self.failed.remove(&key);
        self.watches.insert(key, watch);
    }

    /// Says on the Games page why the game `key` was not started, for a start asked for in front
    /// of the game.
    pub fn not_started(&mut self, key: String, name: String, message: Msg) {
        self.failed.insert(key.clone(), Failed { key, name, message });
    }

    pub fn dismiss(&mut self, key: &str) {
        self.failed.remove(key);
    }

    pub fn view(&self) -> View {
        View {
            starting: self.watches.iter().filter(|(_, w)| !w.late).map(|(k, _)| k.clone()).collect(),
            failed: self.failed.values().cloned().collect(),
        }
    }

    /// The player's answer, asked before Play started it, to the online warning of the game whose
    /// profile is `profile`, while Play waits for that game or found it in the last `HANDOVER`:
    /// true for Start with head tracking.
    pub fn online_answer(&self, profile: &Path, now: Instant) -> Option<bool> {
        let profile = &profile_key(profile);
        match self.watches.values().find(|w| w.profile == *profile) {
            Some(w) => w.online,
            None => self.found.get(profile).filter(|(at, _)| now.duration_since(*at) < HANDOVER).and_then(|(_, online)| *online),
        }
    }

    /// Play started the game whose profile is `profile`: it waits for it, or found it in the last
    /// `HANDOVER`. Auto head tracking says nothing in front of such a game: the player answered in Headstart.
    pub fn started(&self, profile: &Path, now: Instant) -> bool {
        let profile = &profile_key(profile);
        self.watches.values().any(|w| w.profile == *profile) || self.found.get(profile).is_some_and(|(at, _)| now.duration_since(*at) < HANDOVER)
    }

    /// As `started`, of one process that has run for `age`: one that began after Play found its
    /// game is another start, however soon it came.
    pub fn started_process(&self, profile: &Path, age: Duration, now: Instant) -> bool {
        let profile = &profile_key(profile);
        self.watches.values().any(|w| w.profile == *profile) || self.found.get(profile).is_some_and(|(at, _)| age.saturating_add(AGE_SLACK) >= now.duration_since(*at))
    }

    pub fn waiting(&self) -> bool {
        !self.watches.is_empty()
    }

    /// Says which games have not come up `START_WAIT` after Play. Returns what to log.
    fn say_late(&mut self, now: Instant) -> Vec<String> {
        let mut log = Vec::new();
        let seconds = START_WAIT.as_secs().to_string();
        let minutes = (GIVE_UP.as_secs() / 60).to_string();
        for (key, w) in self.watches.iter_mut() {
            if w.came_up || w.late || now.duration_since(w.since) < START_WAIT {
                continue;
            }
            w.late = true;
            // A game picked by its folder or main class is known only once a backend claims it.
            let unseen = w.own_exes.is_empty();
            // The plugin comes out of its game sooner than Play stops waiting.
            let waiting = w.attach && !crate::plugin_games::is_plugin(key);
            let message = match (unseen, waiting) {
                (true, true) => msg!("play.late.unseen_waiting", game = &w.name, seconds = &seconds, minutes = &minutes),
                (true, false) => msg!("play.late.unseen", game = &w.name, seconds = &seconds),
                (false, true) => msg!("play.late.not_started_waiting", game = &w.name, seconds = &seconds, minutes = &minutes),
                (false, false) => msg!("play.late.not_started", game = &w.name, seconds = &seconds),
            };
            let logged = if unseen { "was not found by a backend" } else { "showed no process" };
            self.failed.insert(key.clone(), Failed { key: key.clone(), name: w.name.clone(), message });
            log.push(format!("Play's start of {} {logged} within {seconds} s, so the Games page says it did not start", w.name));
        }
        log
    }

    /// Stops waiting for the games Play started `GIVE_UP` ago. Returns what to log.
    fn give_up(&mut self, now: Instant) -> Vec<String> {
        let mut log = Vec::new();
        let over: Vec<String> = self.watches.iter().filter(|(_, w)| now.duration_since(w.since) >= GIVE_UP).map(|(k, _)| k.clone()).collect();
        for key in over {
            let w = self.watches.remove(&key).expect("listed just now");
            log.push(format!("Play stopped waiting for {}, {} minutes after Play", w.name, GIVE_UP.as_secs() / 60));
            // A start already said not to have started keeps that line, or none once dismissed.
            if !w.attach || w.late {
                continue;
            }
            let mut message = msg!("play.gave_up", game = &w.name, minutes = (GIVE_UP.as_secs() / 60).to_string());
            if let Some(p) = w.last_problem {
                message = message.because(format!("a process HeadStart looked at could not be read: {p}"));
            }
            self.failed.insert(key.clone(), Failed { key, name: w.name, message });
        }
        log
    }
}

/// What looking for one watch's game found.
enum Look {
    Found { pid: u32, loaded: bool },
    NotYet { not_it: BTreeMap<u32, (String, Instant)>, problem: Option<String> },
}

fn look(world: &dyn World, w: &Watch, windowed: &[(u32, String)], now: Instant) -> Look {
    let mut not_it: BTreeMap<u32, (String, Instant)> =
        w.not_it.iter().filter(|(pid, (name, _))| windowed.iter().any(|(p, n)| p == *pid && n == name)).map(|(p, s)| (*p, s.clone())).collect();
    let mut problem = None;
    for (pid, name) in windowed {
        if !w.exes.is_empty() && !w.exes.iter().any(|e| glob(e, name)) {
            continue;
        }
        if not_it.get(pid).is_some_and(|(_, at)| now.duration_since(*at) < LOOK_AGAIN) {
            continue;
        }
        match world.claimed(*pid) {
            Ok(Claimed { profile: Some(p), loaded }) if profile_key(&p) == w.profile => return Look::Found { pid: *pid, loaded },
            Ok(_) => {}
            Err(e) => problem = Some(format!("{name}: {e}")),
        }
        not_it.insert(*pid, (name.clone(), now));
    }
    Look::NotYet { not_it, problem }
}

/// A listing every watch needed failed, so each one shows why.
fn note_on_every_watch(plays: &parking_lot::Mutex<Plays>, problem: String) {
    for w in plays.lock().watches.values_mut() {
        w.last_problem = Some(problem.clone());
    }
}

/// Updates the live watch `key`, still `w`'s generation, after a look that did not find the game:
/// the processes found not to be it, the last problem, and whether a process of it has run
/// (`up`), which takes back a "did not start" the page shows.
fn keep_watching(
    plays: &parking_lot::Mutex<Plays>,
    key: &str,
    w: &Watch,
    not_it: BTreeMap<u32, (String, Instant)>,
    problem: Option<String>,
    up: Option<u32>,
    log: &mut Vec<String>,
) {
    let mut guard = plays.lock();
    let p = &mut *guard;
    let Some(live) = p.watches.get_mut(key).filter(|l| l.generation == w.generation) else { return };
    live.not_it = not_it;
    if problem.is_some() {
        live.last_problem = problem;
    }
    if let Some(pid) = up {
        live.came_up = true;
        if live.late {
            live.late = false;
            p.failed.remove(key);
            log.push(format!("Play's start of {} came up late, as process {pid}", w.name));
        }
    }
}

/// Turns head tracking on in `pid`, the game `w` watched for, found with none loaded. Returns
/// the message the Games page keeps when it could not.
fn turn_on_found(world: &dyn World, w: &Watch, pid: u32, log: &mut Vec<String>) -> Option<Msg> {
    match world.turn_on(pid, w.accepted_warning, w.dev_build) {
        Ok(TurnedOn::On) => {
            world.note(pid, if w.dev_build { msg!("play.on_dev_build") } else { msg!("play.on") });
            log.push(format!("Play turned head tracking on in {} (process {pid})", w.name));
            None
        }
        Ok(TurnedOn::Waiting(why)) => {
            log.push(format!("Play's start of {} (process {pid}) is not on yet: {why}", w.name));
            None
        }
        // Turned on by hand while Play's load waited its turn.
        Err(e) if world.claimed(pid).is_ok_and(|c| c.loaded) => {
            log.push(format!("Play's start of {} (process {pid}) was turned on another way meanwhile: {e}", w.name));
            None
        }
        Err(e) => {
            world.note(pid, e.clone().within(msg!("play.note_failed_unsaid"), |why| msg!("play.note_failed", why = why)));
            log.push(format!("Play could not turn head tracking on in {} (process {pid}): {e}", w.name));
            Some(e.within(msg!("play.failed_unsaid", game = &w.name), |why| msg!("play.failed", game = &w.name, why = why)))
        }
    }
}

/// One look for every game Play started. The plays lock is held only to read and write the
/// watches, never across a probe or a load. Returns what to log.
pub fn step(plays: &parking_lot::Mutex<Plays>, world: &dyn World, now: Instant) -> Vec<String> {
    let (mut log, watches) = {
        let mut p = plays.lock();
        let log = p.give_up(now);
        let watches: Vec<(String, Watch)> = p.watches.iter().map(|(k, w)| (k.clone(), w.clone())).collect();
        (log, watches)
    };
    if watches.is_empty() {
        return log;
    }
    let windowed = match world.windowed() {
        Ok(w) => w,
        Err(e) => {
            note_on_every_watch(plays, format!("listing the open windows: {e}"));
            log.extend(listing_fault(plays, format!("Play's watch could not list the windows: {e}")));
            return log;
        }
    };
    let running = if watches.iter().any(|(_, w)| !w.came_up && !w.own_exes.is_empty()) {
        match world.running() {
            Ok(r) => r,
            Err(e) => {
                note_on_every_watch(plays, format!("listing the running processes: {e}"));
                log.extend(listing_fault(plays, format!("Play's watch could not list the running processes: {e}")));
                return log;
            }
        }
    } else {
        Vec::new()
    };
    plays.lock().listing_fault = None;
    for (key, w) in watches {
        let up = if w.came_up { None } else { running.iter().find(|(_, n)| w.own_exes.iter().any(|e| glob(e, n))).map(|(pid, _)| *pid) };
        let outcome = if !w.attach {
            // Started without head tracking: its process is all the page waits for, and the
            // game is never probed.
            let Some(pid) = up else { continue };
            log.push(format!("Play's start of {} came up as process {pid}", w.name));
            world.started_without(pid, &w.name);
            None
        } else {
            match look(world, &w, &windowed, now) {
                Look::NotYet { not_it, problem } => {
                    keep_watching(plays, &key, &w, not_it, problem, up, &mut log);
                    continue;
                }
                Look::Found { pid, loaded: true } => {
                    log.push(format!("Play's start of {} came up as process {pid}, already on", w.name));
                    None
                }
                Look::Found { pid, loaded: false } => turn_on_found(world, &w, pid, &mut log),
            }
        };
        let mut p = plays.lock();
        if p.watches.get(&key).is_some_and(|l| l.generation == w.generation) {
            p.watches.remove(&key);
            p.found.retain(|_, (at, _)| now.duration_since(*at) < HANDOVER);
            p.found.insert(w.profile.clone(), (now, w.online));
            // The only line a live watch can have says the game did not start, and it has.
            p.failed.remove(&key);
            if let Some(message) = outcome {
                p.failed.insert(key.clone(), Failed { key, name: w.name, message });
            }
        }
    }
    // After the look, so a game that came up this second is not said to be late.
    log.extend(plays.lock().say_late(now));
    log
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::catalog::OnlineWarning;
    use parking_lot::Mutex;
    use std::cell::RefCell;

    fn game(manual: Option<&'static str>) -> CatalogGame {
        CatalogGame {
            name: "Far Cry 3".into(),
            exes: vec!["farcry3_d3d11.exe".into(), "FarCry3.exe".into()],
            manual_anticheat: manual,
            path: PathBuf::from(r"C:\b\dunia\profiles\farcry3_d3d11.toml"),
            ..CatalogGame::default()
        }
    }

    const PROFILE: &str = r"C:\b\dunia\profiles\farcry3_d3d11.toml";

    type FakeWindow = (u32, String, Result<Claimed, String>);

    /// Processes by id: executable name, what they are, and whether a load into them works.
    #[derive(Default)]
    struct Fake {
        windows: RefCell<Vec<FakeWindow>>,
        loads: RefCell<Vec<(u32, bool)>>,
        /// The processes turned on with their package's dev build.
        dev_loads: RefCell<Vec<u32>>,
        looked: RefCell<Vec<u32>>,
        notes: RefCell<Vec<(u32, String)>>,
        load_fails: Option<String>,
        /// The game's package downloads first, and the game is turned on once it is in.
        downloads: bool,
        /// The load fails, but the game is found on after it: turned on by hand meanwhile.
        on_by_hand: bool,
        windows_fail: bool,
        running_fails: bool,
        /// Processes with no window: id and executable name.
        windowless: RefCell<Vec<(u32, String)>>,
        /// The processes said to be started without head tracking, with the game's name.
        without: RefCell<Vec<(u32, String)>>,
    }

    impl Fake {
        fn open(&self, pid: u32, name: &str, claimed: Result<Claimed, String>) {
            self.windows.borrow_mut().retain(|(p, _, _)| *p != pid);
            self.windows.borrow_mut().push((pid, name.into(), claimed));
        }
    }

    fn game_claim(loaded: bool) -> Result<Claimed, String> {
        Ok(Claimed { profile: Some(PathBuf::from(PROFILE)), loaded })
    }

    fn nothing() -> Result<Claimed, String> {
        Ok(Claimed { profile: None, loaded: false })
    }

    impl World for Fake {
        fn windowed(&self) -> Result<Vec<(u32, String)>, String> {
            if self.windows_fail {
                return Err("out of memory".into());
            }
            Ok(self.windows.borrow().iter().map(|(p, n, _)| (*p, n.clone())).collect())
        }
        fn running(&self) -> Result<Vec<(u32, String)>, String> {
            if self.running_fails {
                return Err("the snapshot failed".into());
            }
            Ok(self.windows.borrow().iter().map(|(p, n, _)| (*p, n.clone())).chain(self.windowless.borrow().iter().cloned()).collect())
        }
        fn claimed(&self, pid: u32) -> Result<Claimed, String> {
            self.looked.borrow_mut().push(pid);
            self.windows.borrow().iter().find(|(p, _, _)| *p == pid).expect("looked at a listed process").2.clone()
        }
        fn turn_on(&self, pid: u32, accepted_warning: bool, dev_build: bool) -> Result<TurnedOn, Msg> {
            self.loads.borrow_mut().push((pid, accepted_warning));
            if dev_build {
                self.dev_loads.borrow_mut().push(pid);
            }
            if self.on_by_hand {
                let name = self.windows.borrow().iter().find(|(p, _, _)| *p == pid).unwrap().1.clone();
                self.open(pid, &name, game_claim(true));
                return Err("HeadStart is already on in this game".into());
            }
            match &self.load_fails {
                Some(e) => Err(e.clone().into()),
                None if self.downloads => Ok(TurnedOn::Waiting("HeadStart is downloading it".into())),
                None => Ok(TurnedOn::On),
            }
        }
        fn note(&self, pid: u32, note: Msg) {
            self.notes.borrow_mut().push((pid, note.to_string()));
        }
        fn started_without(&self, pid: u32, name: &str) {
            self.without.borrow_mut().push((pid, name.into()));
        }
    }

    fn played(manual: Option<&'static str>, accepted: bool, at: Instant) -> Mutex<Plays> {
        let mut plays = Plays::default();
        plays.watch("dunia/Far Cry 3".into(), watch_for(&game(manual), true, (accepted, false), false, at).unwrap());
        Mutex::new(plays)
    }

    #[test]
    fn a_late_plugin_game_is_not_said_to_be_waited_for() {
        let t = Instant::now();
        let mut plays = Plays::default();
        for key in ["prism3d/Euro Truck Simulator 2", "dunia/Far Cry 3"] {
            plays.watch(key.into(), watch_for(&game(None), true, (false, false), false, t).unwrap());
        }
        plays.say_late(t + START_WAIT);
        let said = |key: &str| plays.failed[key].message.key;
        assert_eq!(said("prism3d/Euro Truck Simulator 2"), "play.late.not_started");
        assert_eq!(said("dunia/Far Cry 3"), "play.late.not_started_waiting");
    }

    #[test]
    fn waits_past_the_launcher_and_turns_the_game_on_once() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(10, "UbisoftConnect.exe", nothing());
        step(&plays, &world, t);
        assert!(world.looked.borrow().is_empty(), "the launcher's executable is not one the profile names");
        assert!(plays.lock().waiting());
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t + Duration::from_secs(40));
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);
        assert_eq!(*world.notes.borrow(), vec![(11, "Turned on by Play".to_string())]);
        assert!(!plays.lock().waiting());
        assert!(plays.lock().view().failed.is_empty());
        // Forgotten: the next start of it from outside Headstart is Auto head tracking's.
        step(&plays, &world, t + Duration::from_secs(41));
        assert_eq!(world.loads.borrow().len(), 1);
    }

    #[test]
    fn only_a_start_from_a_dev_build_s_tile_turns_the_game_on_with_the_dev_build() {
        let t = Instant::now();
        let world = Fake::default();
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&played(None, false, t), &world, t);
        assert!(world.dev_loads.borrow().is_empty(), "a start from the game's own tile");

        let world = Fake::default();
        world.open(12, "FarCry3.exe", game_claim(false));
        let mut plays = Plays::default();
        let dev = CatalogGame { name: "Far Cry 3 (dev build)".into(), prerelease: Some("Dev build 1.1.0-dev.2 of Far Cry 3 Head Tracking".into()), dev_build: true, ..game(None) };
        assert!(watch_for(&dev, true, (false, false), false, t).is_err(), "a build that parks pre-release games never starts one");
        plays.watch("dunia/Far Cry 3 (dev build)".into(), watch_for(&dev, true, (false, false), true, t).unwrap());
        step(&Mutex::new(plays), &world, t);
        assert_eq!((world.loads.borrow().clone(), world.dev_loads.borrow().clone()), (vec![(12, false)], vec![12]));
        assert_eq!(*world.notes.borrow(), vec![(12, "Turned on by Play, with its dev build".to_string())]);
    }

    #[test]
    fn a_game_auto_mode_already_turned_on_is_left_as_it_is() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(11, "farcry3_d3d11.exe", game_claim(true));
        step(&plays, &world, t);
        assert!(world.loads.borrow().is_empty());
        assert!(world.notes.borrow().is_empty(), "Auto head tracking's note stays");
        assert!(!plays.lock().waiting());
        assert!(plays.lock().view().failed.is_empty());
    }

    #[test]
    fn a_game_turned_on_by_hand_while_plays_load_waited_is_not_a_failure() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake { on_by_hand: true, ..Fake::default() };
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t);
        assert_eq!(world.loads.borrow().len(), 1);
        assert!(world.notes.borrow().is_empty(), "the page keeps what Turn on said");
        assert!(!plays.lock().waiting());
        assert!(plays.lock().view().failed.is_empty());
    }

    #[test]
    fn waits_while_its_window_is_up_before_a_backend_claims_it_and_looks_again_later() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(11, "FarCry3.exe", nothing());
        step(&plays, &world, t);
        step(&plays, &world, t + Duration::from_secs(1));
        assert_eq!(*world.looked.borrow(), vec![11], "looked at once, then left a while");
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t + LOOK_AGAIN);
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);
    }

    #[test]
    fn another_game_on_the_same_executable_is_not_it() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(11, "FarCry3.exe", Ok(Claimed { profile: Some(PathBuf::from(r"C:\b\dunia\profiles\other.toml")), loaded: false }));
        step(&plays, &world, t);
        assert!(world.loads.borrow().is_empty());
        assert!(plays.lock().waiting());
    }

    #[test]
    fn gives_up_after_ten_minutes_with_a_line_for_the_page() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(11, "FarCry3.exe", Err("access is denied".into()));
        step(&plays, &world, t + GIVE_UP - Duration::from_secs(1));
        assert!(plays.lock().waiting());
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t + GIVE_UP);
        assert!(world.loads.borrow().is_empty(), "too late: the game is the player's to turn on now");
        assert!(!plays.lock().waiting());
        let failed = plays.lock().view().failed;
        let [Failed { key, name, message }] = failed.as_slice() else { panic!("{failed:?}") };
        assert_eq!((key.as_str(), name.as_str()), ("dunia/Far Cry 3", "Far Cry 3"));
        assert_eq!(
            message.to_string(),
            "HeadStart did not find Far Cry 3 running within 10 minutes of Play, so it did not turn head tracking on in it. Once it runs, turn it on from its page under Running games (a process HeadStart looked at could not be read: FarCry3.exe: access is denied)"
        );
        plays.lock().dismiss("dunia/Far Cry 3");
        assert!(plays.lock().view().failed.is_empty());
    }

    #[test]
    fn says_on_giving_up_when_the_windows_could_not_be_listed() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake { windows_fail: true, ..Fake::default() };
        assert_eq!(step(&plays, &world, t), vec!["Play's watch could not list the windows: out of memory".to_string()]);
        assert!(step(&plays, &world, t + Duration::from_secs(1)).is_empty(), "a fault that stays is logged once");
        let world = Fake { windows_fail: false, ..world };
        step(&plays, &world, t + Duration::from_secs(2));
        let world = Fake { windows_fail: true, ..world };
        assert_eq!(step(&plays, &world, t + Duration::from_secs(3)).len(), 1, "a fault that comes back after a look that worked is logged again");
        step(&plays, &world, t + GIVE_UP);
        assert!(plays.lock().view().failed[0].message.to_string().ends_with("(a process HeadStart looked at could not be read: listing the open windows: out of memory)"));
    }

    #[test]
    fn a_load_that_fails_is_tried_once_and_said() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake { load_fails: Some("the game closed".into()), ..Fake::default() };
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t);
        step(&plays, &world, t + Duration::from_secs(1));
        assert_eq!(world.loads.borrow().len(), 1);
        assert_eq!(plays.lock().view().failed[0].message.to_string(), "HeadStart could not turn head tracking on in Far Cry 3 (the game closed)");
        assert_eq!(*world.notes.borrow(), vec![(11, "Play could not turn it on (the game closed)".to_string())]);
        // Play again starts afresh.
        plays.lock().watch("dunia/Far Cry 3".into(), watch_for(&game(None), true, (false, false), false, t).unwrap());
        assert!(plays.lock().view().failed.is_empty());
    }

    #[test]
    fn a_game_whose_package_downloads_first_ends_the_watch_with_no_failure_and_no_note() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake { downloads: true, ..Fake::default() };
        world.open(11, "FarCry3.exe", game_claim(false));
        assert_eq!(step(&plays, &world, t), vec!["Play's start of Far Cry 3 (process 11) is not on yet: HeadStart is downloading it".to_string()]);
        step(&plays, &world, t + Duration::from_secs(1));
        assert_eq!(world.loads.borrow().len(), 1);
        assert!(plays.lock().view().failed.is_empty());
        assert!(world.notes.borrow().is_empty(), "the page keeps the download's own note");
    }

    #[test]
    fn punkbuster_is_watched_only_with_the_warning_accepted_and_loads_with_it() {
        let t = Instant::now();
        let pb = game(Some("PunkBuster"));
        assert_eq!(watch_for(&pb, true, (false, false), false, t).unwrap_err().to_string(), "Accept the PunkBuster warning for Play to turn Far Cry 3 on");
        // Cancel on the warning: Play starts it and Headstart stays out.
        assert!(!watch_for(&pb, false, (false, false), false, t).unwrap().attach);
        let plays = played(Some("PunkBuster"), true, t);
        let world = Fake::default();
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t);
        assert_eq!(*world.loads.borrow(), vec![(11, true)]);
    }

    #[test]
    fn a_game_that_may_ban_online_is_asked_about_before_play_and_the_answer_stands_for_the_run() {
        let t = Instant::now();
        let online = CatalogGame { online_warning: Some(OnlineWarning::MayBan { why: "e".into(), advice: None }), ..game(None) };
        assert_eq!(
            watch_for(&online, true, (false, false), false, t).unwrap_err().to_string(),
            "HeadStart starts Far Cry 3 with head tracking only once you accept the warning about playing it online"
        );
        let profile = Path::new(PROFILE);

        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&online, true, (false, true), false, t).unwrap());
        assert_eq!(plays.lock().online_answer(profile, t), Some(true));
        assert_eq!(plays.lock().online_answer(Path::new(r"C:\b\other.toml"), t), None);

        // Start without head tracking: the answer stands until the game is up, then the process keeps it.
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&online, false, (false, false), false, t).unwrap());
        assert_eq!(plays.lock().online_answer(profile, t), Some(false));
        let world = Fake::default();
        world.windowless.borrow_mut().push((11, "FarCry3.exe".into()));
        step(&plays, &world, t);
        assert_eq!(*world.without.borrow(), vec![(11, "Far Cry 3".to_string())]);
        // A second process the game hands over to soon after takes the answer too; a run started later does not.
        assert_eq!(plays.lock().online_answer(profile, t + Duration::from_secs(30)), Some(false));
        assert!(plays.lock().started(profile, t + Duration::from_secs(30)));
        assert_eq!(plays.lock().online_answer(profile, t + HANDOVER), None);
        assert!(!plays.lock().started(profile, t + HANDOVER));
        let later = t + Duration::from_secs(30);
        assert!(plays.lock().started_process(profile, Duration::from_secs(31), later), "the process Play found");
        assert!(plays.lock().started_process(profile, Duration::from_secs(90), later), "its window was slow to come up");
        assert!(!plays.lock().started_process(profile, Duration::from_secs(6), later), "one started some other way since");

        // A game with no warning has no answer to keep, but Play started it all the same.
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&game(None), false, (false, false), false, t).unwrap());
        assert_eq!(plays.lock().online_answer(profile, t), None);
        assert!(plays.lock().started(profile, t));
        let world = Fake::default();
        world.windowless.borrow_mut().push((11, "FarCry3.exe".into()));
        step(&plays, &world, t);
        assert_eq!(*world.without.borrow(), vec![(11, "Far Cry 3".to_string())]);
        assert!(plays.lock().started(profile, t));
    }

    const KEY: &str = "dunia/Far Cry 3";

    fn starting(plays: &Mutex<Plays>) -> Vec<String> {
        plays.lock().view().starting
    }

    fn lines(plays: &Mutex<Plays>) -> Vec<String> {
        plays.lock().view().failed.into_iter().map(|f| f.message.to_string()).collect()
    }

    #[test]
    fn a_start_cancelled_in_the_store_is_said_not_to_have_started_after_a_minute() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(10, "steamwebhelper.exe", nothing());
        assert!(step(&plays, &world, t + START_WAIT - Duration::from_secs(1)).is_empty());
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
        assert!(lines(&plays).is_empty());
        assert_eq!(
            step(&plays, &world, t + START_WAIT),
            vec!["Play's start of Far Cry 3 showed no process within 60 s, so the Games page says it did not start".to_string()]
        );
        assert!(starting(&plays).is_empty(), "the page offers Play again");
        assert_eq!(
            lines(&plays),
            vec!["Far Cry 3 did not start within 60 seconds of Play. If its start was cancelled, press Play to try again. If it is still on its way (an update, or a launch option to pick), HeadStart turns head tracking on once it runs, up to 10 minutes after Play".to_string()]
        );
        assert!(step(&plays, &world, t + START_WAIT + Duration::from_secs(1)).is_empty(), "said once");
        plays.lock().watch(KEY.into(), watch_for(&game(None), true, (false, false), false, t + START_WAIT).unwrap());
        assert_eq!(starting(&plays), vec![KEY.to_string()], "Play again waits afresh");
        assert!(lines(&plays).is_empty());
    }

    #[test]
    fn a_cancelled_start_whose_line_was_dismissed_says_nothing_more_when_headstart_stops_waiting() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        step(&plays, &world, t + START_WAIT);
        plays.lock().dismiss(KEY);
        assert_eq!(step(&plays, &world, t + GIVE_UP), vec!["Play stopped waiting for Far Cry 3, 10 minutes after Play".to_string()]);
        assert!(!plays.lock().waiting());
        assert!(lines(&plays).is_empty());
    }

    #[test]
    fn a_game_that_comes_up_in_the_second_the_minute_runs_out_is_not_said_to_be_late() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.open(11, "FarCry3.exe", nothing());
        assert!(step(&plays, &world, t + START_WAIT).is_empty());
        assert!(lines(&plays).is_empty());
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
    }

    #[test]
    fn a_game_picked_by_its_folder_is_said_not_to_have_been_seen_rather_than_not_started() {
        let t = Instant::now();
        let mut source = game(None);
        source.exes = Vec::new();
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&source, true, (false, false), false, t).unwrap());
        let world = Fake::default();
        assert_eq!(
            step(&plays, &world, t + START_WAIT),
            vec!["Play's start of Far Cry 3 was not found by a backend within 60 s, so the Games page says it did not start".to_string()]
        );
        assert!(lines(&plays)[0].starts_with("HeadStart has not seen Far Cry 3 come up within 60 seconds of Play. If its start was cancelled"));
    }

    #[test]
    fn a_failed_process_list_is_said_and_neither_probes_a_start_without_head_tracking_nor_calls_it_late() {
        let t = Instant::now();
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&game(None), false, (false, false), false, t).unwrap());
        let world = Fake { running_fails: true, ..Fake::default() };
        world.open(11, "FarCry3.exe", game_claim(false));
        assert_eq!(step(&plays, &world, t + START_WAIT), vec!["Play's watch could not list the running processes: the snapshot failed".to_string()]);
        assert!(step(&plays, &world, t + START_WAIT).is_empty(), "a fault that stays is logged once");
        assert!(world.looked.borrow().is_empty());
        assert!(lines(&plays).is_empty());
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
    }

    #[test]
    fn a_start_held_up_in_the_store_takes_the_line_away_when_it_comes_up_and_is_still_turned_on() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        step(&plays, &world, t + START_WAIT);
        assert_eq!(lines(&plays).len(), 1);
        // Its window is up before a backend claims it.
        world.open(11, "FarCry3.exe", nothing());
        assert_eq!(step(&plays, &world, t + Duration::from_secs(200)), vec!["Play's start of Far Cry 3 came up late, as process 11".to_string()]);
        assert!(lines(&plays).is_empty());
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
        world.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t + Duration::from_secs(210));
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);
        assert!(!plays.lock().waiting());
        assert!(lines(&plays).is_empty());
    }

    #[test]
    fn a_java_game_found_after_the_line_takes_it_away_and_another_java_program_is_not_it() {
        let t = Instant::now();
        let mut java = game(None);
        java.exes = Vec::new();
        java.java_mains = vec!["net.minecraft.client.main.Main".into()];
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&java, true, (false, false), false, t).unwrap());
        let world = Fake::default();
        world.windowless.borrow_mut().push((9, "javaw.exe".into()));
        step(&plays, &world, t + START_WAIT);
        assert_eq!(lines(&plays).len(), 1);
        world.open(11, "javaw.exe", game_claim(false));
        step(&plays, &world, t + Duration::from_secs(90));
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);
        assert!(lines(&plays).is_empty());
        assert!(!plays.lock().waiting());
    }

    #[test]
    fn a_game_still_starting_in_a_process_with_no_window_is_not_said_to_have_failed() {
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Fake::default();
        world.windowless.borrow_mut().push((11, "FARCRY3.EXE".into()));
        step(&plays, &world, t + Duration::from_secs(20));
        step(&plays, &world, t + START_WAIT * 5);
        assert!(lines(&plays).is_empty());
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
    }

    #[test]
    fn a_start_without_head_tracking_is_starting_until_its_process_runs_and_is_never_turned_on() {
        let t = Instant::now();
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&game(None), false, (false, false), false, t).unwrap());
        let world = Fake::default();
        step(&plays, &world, t);
        assert_eq!(starting(&plays), vec![KEY.to_string()]);
        step(&plays, &world, t + START_WAIT);
        assert_eq!(lines(&plays), vec!["Far Cry 3 did not start within 60 seconds of Play. If its start was cancelled, press Play to try again".to_string()]);
        world.open(11, "FarCry3.exe", game_claim(false));
        assert_eq!(step(&plays, &world, t + Duration::from_secs(70)), vec!["Play's start of Far Cry 3 came up as process 11".to_string()]);
        assert!(world.looked.borrow().is_empty(), "its process is all it waits for");
        assert!(world.loads.borrow().is_empty());
        assert!(!plays.lock().waiting());
        assert!(lines(&plays).is_empty());
    }

    #[test]
    fn a_start_without_head_tracking_that_never_comes_up_keeps_its_line_and_is_forgotten() {
        let t = Instant::now();
        let plays = Mutex::new(Plays::default());
        plays.lock().watch(KEY.into(), watch_for(&game(None), false, (false, false), false, t).unwrap());
        let world = Fake::default();
        step(&plays, &world, t + START_WAIT);
        assert_eq!(step(&plays, &world, t + GIVE_UP), vec!["Play stopped waiting for Far Cry 3, 10 minutes after Play".to_string()]);
        assert!(!plays.lock().waiting());
        assert_eq!(lines(&plays), vec!["Far Cry 3 did not start within 60 seconds of Play. If its start was cancelled, press Play to try again".to_string()]);
    }

    #[test]
    fn turns_a_pre_release_game_on_only_where_pre_release_games_are_shown() {
        let t = Instant::now();
        let mut pre = game(None);
        pre.prerelease = Some("the gun swings".into());
        assert_eq!(watch_for(&pre, true, (false, false), false, t).unwrap_err().to_string(), "Pre-release, parked until its profile is fixed: the gun swings");
        assert!(!watch_for(&pre, false, (false, false), false, t).unwrap().attach);
        assert!(watch_for(&pre, true, (false, false), true, t).unwrap().attach);
    }

    #[test]
    fn never_watches_a_game_whose_profile_names_eac_or_battleye_without_a_start_without_it() {
        let t = Instant::now();
        let mut eac = game(None);
        eac.refused_anticheat = Some("Easy Anti-Cheat");
        assert_eq!(watch_for(&eac, true, (false, false), false, t).unwrap_err(), refused_by_profile("Easy Anti-Cheat"));
        assert!(!watch_for(&eac, false, (false, false), false, t).unwrap().attach);
        eac.no_anticheat = Some(headstart_core::catalog::ExeStart {
            exe: "FarCry3.exe".into(),
            args: Vec::new(),
            dir: None,
            skips: "Launcher.exe".into(),
            evidence: "e".into(),
            online: Some("o".into()),
        });
        assert!(watch_for(&eac, true, (false, false), false, t).unwrap().attach, "Play starts it without, so the load's own checks decide");
    }

    #[test]
    fn a_java_game_is_looked_for_in_the_java_launchers_and_one_picked_by_mod_folder_in_every_window() {
        let t = Instant::now();
        let mut java = game(None);
        java.exes = Vec::new();
        java.java_mains = vec!["net.minecraft.client.main.Main".into()];
        let plays = Mutex::new(Plays::default());
        plays.lock().watch("java/Minecraft".into(), watch_for(&java, true, (false, false), false, t).unwrap());
        let world = Fake::default();
        world.open(10, "MinecraftLauncher.exe", nothing());
        world.open(11, "javaw.exe", game_claim(false));
        step(&plays, &world, t);
        assert_eq!(*world.looked.borrow(), vec![11]);
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);

        let mut source = game(None);
        source.exes = Vec::new();
        let plays = Mutex::new(Plays::default());
        plays.lock().watch("source/Mod".into(), watch_for(&source, true, (false, false), false, t).unwrap());
        let world = Fake::default();
        world.open(10, "steam.exe", nothing());
        world.open(11, "hl2.exe", game_claim(false));
        step(&plays, &world, t);
        assert_eq!(*world.looked.borrow(), vec![10, 11]);
        assert_eq!(*world.loads.borrow(), vec![(11, false)]);
    }

    #[test]
    fn a_new_play_while_a_look_runs_keeps_its_own_watch() {
        struct Again<'a>(&'a Mutex<Plays>, Fake);
        impl World for Again<'_> {
            fn windowed(&self) -> Result<Vec<(u32, String)>, String> {
                self.1.windowed()
            }
            fn running(&self) -> Result<Vec<(u32, String)>, String> {
                self.1.running()
            }
            fn claimed(&self, pid: u32) -> Result<Claimed, String> {
                self.1.claimed(pid)
            }
            fn turn_on(&self, pid: u32, accepted: bool, dev_build: bool) -> Result<TurnedOn, Msg> {
                // Play pressed again while the first start loads.
                self.0.lock().watch("dunia/Far Cry 3".into(), watch_for(&game(None), true, (false, false), false, Instant::now()).unwrap());
                self.1.turn_on(pid, accepted, dev_build)?;
                Err("the game closed".into())
            }
            fn note(&self, pid: u32, note: Msg) {
                self.1.note(pid, note)
            }
            fn started_without(&self, pid: u32, name: &str) {
                self.1.started_without(pid, name)
            }
        }
        let t = Instant::now();
        let plays = played(None, false, t);
        let world = Again(&plays, Fake::default());
        world.1.open(11, "FarCry3.exe", game_claim(false));
        step(&plays, &world, t);
        assert!(plays.lock().waiting());
        assert!(plays.lock().view().failed.is_empty());
    }
}
