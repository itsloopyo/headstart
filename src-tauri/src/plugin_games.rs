// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The games that load HeadStart's plugin themselves (`headstart_core::scs`). HeadStart loads
//! nothing into them. The player sets the game up once, after a warning about TruckersMP, which
//! can ban for tools and has a launcher of its own that HeadStart has no part in. So the plugin is
//! where a game would load it only from Play, or from the start of a game started some other way
//! (`slip_in`), until the game has: then it is moved aside, and once the game has closed it comes
//! out with HeadStart's controls. What a HeadStart that stopped left in is taken out by the next
//! one, or by its uninstaller (`headstart-cli plugin-remove`).

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc;
use std::time::{Duration, Instant};

use headstart_core::locale::Msg;
use headstart_core::prefs::game;
use headstart_core::scs::{self, Build, Place};
use headstart_core::{game_files, msg, process, stores};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::auto::{self, Fix, Fixable};
use crate::games::backends;
use crate::launch::{self, catalog_game};
use crate::relays::{updating, Load, ENABLING};
use crate::settings::{Edit, Key, Setting};
use crate::tracker::PLAYERS;
use crate::{applog, new_games, tray, App, PRERELEASE_SHOWN};

/// The plugin games' ports, out of the range a socket bound to port 0 is given (relays.rs's
/// GAME_PORTS says why that matters).
const PORTS: std::ops::Range<u16> = if cfg!(windows) { 49136..49152 } else { 22984..23000 };

/// The first of the ports the plugin in `game` listens on, one for each player's relay. The game
/// starts without HeadStart choosing a port for it, so each has its own, clear of those the other
/// games are given.
fn port(game: &scs::Game) -> u16 {
    let at = scs::GAMES.iter().position(|g| g == game).expect("the game is one of GAMES");
    PORTS.start + (at * PLAYERS) as u16
}

/// How long Play's game has to come up before the plugin comes out again: Steam can ask how to
/// start it first.
const START_WAIT: Duration = Duration::from_secs(5 * 60);
/// How long the game stays closed before the plugin comes out. One that starts itself again
/// before it has loaded the plugin is gone for a moment.
const CLOSE_WAIT: Duration = Duration::from_secs(5);

/// The plugin's time in a game, from Play until it is out again.
#[derive(Debug, Clone, Copy)]
struct Visit {
    /// Since when the game has not been running.
    idle: Option<Instant>,
    wait: Duration,
}

impl Visit {
    fn played(now: Instant) -> Visit {
        Visit { idle: Some(now), wait: START_WAIT }
    }

    /// A plugin nothing is about to start the game for: a HeadStart that stopped left it in.
    fn left() -> Visit {
        Visit { idle: None, wait: Duration::ZERO }
    }

    /// Whether the plugin is to come out now.
    fn is_over(&mut self, running: bool, now: Instant) -> bool {
        if running {
            *self = Visit { idle: None, wait: CLOSE_WAIT };
            return false;
        }
        now.duration_since(*self.idle.get_or_insert(now)) >= self.wait
    }
}

/// The games the plugin is in, by game key.
static VISITS: Mutex<BTreeMap<String, (Installed, Visit)>> = Mutex::new(BTreeMap::new());

/// Set as HeadStart quits, when Play puts no plugin in any more.
static QUITTING: AtomicBool = AtomicBool::new(false);

/// One installed game that takes the plugin.
#[derive(Clone)]
struct Installed {
    name: String,
    game: &'static scs::Game,
    place: Place,
    /// The plugin this version of the game loads.
    dll: PathBuf,
}

/// The plugin backend's DLL, where this HeadStart has it.
fn plugin_dll(app: &AppHandle) -> Result<Option<PathBuf>, String> {
    Ok(backends(app)?.list.iter().find(|b| b.name == scs::BACKEND).and_then(|b| b.dll.clone()))
}

pub fn is_plugin(key: &str) -> bool {
    key.split_once('/').is_some_and(|(backend, _)| backend == scs::BACKEND)
}

/// The installed game the Games page calls `key`; None when no store has it installed.
fn installed(app: &AppHandle, key: &str) -> Result<Option<Installed>, Msg> {
    installed_as(app, key, false)
}

/// The same, or with `other` the version of it that is not installed, where Steam may have left what
/// HeadStart put in.
fn installed_as(app: &AppHandle, key: &str, #[cfg_attr(windows, allow(unused_variables, reason = "Windows has one version"))] other: bool) -> Result<Option<Installed>, Msg> {
    let game = catalog_game(app, key)?;
    if let (Some(why), false) = (&game.prerelease, PRERELEASE_SHOWN) {
        return Err(headstart_core::profiled::parked_note(why));
    }
    let takes = game.exes.iter().find_map(|e| scs::game_of(e)).ok_or_else(|| format!("{} is not a game that takes the plugin", game.name))?;
    let Some(root) = stores::scan().find(&game.stores)?.and_then(|l| l.root) else { return Ok(None) };
    #[cfg(windows)]
    let (build, documents) = (Build::Windows, scs::documents(&root, game.stores.steam)?);
    #[cfg(not(windows))]
    let (build, documents) = {
        let linux = game.stores.steam.is_some_and(|app| crate::linux_build::installed_as_linux_build(&root, app, &game.exes));
        let build = if linux { Build::Linux } else { Build::Windows };
        match if other { build.other() } else { build } {
            Build::Linux => (Build::Linux, scs::linux_documents()?),
            Build::Windows => (Build::Windows, scs::documents(&root, game.stores.steam)?),
        }
    };
    let dll = build.plugin(&plugin_dll(app)?.ok_or("this HeadStart has no plugin for the game")?);
    Ok(Some(Installed { name: game.name, game: takes, place: Place::new(&root, takes, &documents, build), dll }))
}

fn is_running(game: &scs::Game) -> Result<bool, Msg> {
    Ok(scs::running().map_err(|e| e.to_string())?.iter().any(|(_, g)| *g == game))
}

/// Whether the player set the game up.
fn is_set_up(app: &AppHandle, key: &str) -> Result<bool, Msg> {
    Ok(app.state::<App>().settings_with(|f| f.plugin_game(key))?)
}

/// Takes the plugin out of the game, which must be closed. With `over`, only if its visit still
/// is: Play may have begun another since.
fn take_out(app: &AppHandle, key: &str, i: &Installed, over: bool) -> Result<(), Msg> {
    let out = while_closed(app, i, || {
        if over && !VISITS.lock().get_mut(key).is_some_and(|(_, v)| v.is_over(false, Instant::now())) {
            return Ok(false);
        }
        let any = i.place.holds_any(&i.dll);
        i.place.take_out(&i.dll)?;
        VISITS.lock().remove(key);
        any
    })?;
    if out {
        applog::line(&format!("plugin: taken out of {}", i.name));
    }
    Ok(())
}

/// Takes out what HeadStart left in the version of the game Steam had before the player switched
/// between its Linux and its Windows one. While the game runs, the watch tries again.
#[cfg(not(windows))]
fn clear_other(app: &AppHandle, key: &str) -> Result<(), Msg> {
    let Some(i) = installed_as(app, key, true)? else { return Ok(()) };
    if !i.place.holds_any(&i.dll)? {
        return Ok(());
    }
    if is_running(i.game)? {
        FOUND_LEFT.store(false, Ordering::Relaxed);
        return Ok(());
    }
    while_closed(app, &i, || i.place.take_out(&i.dll))?;
    applog::line(&format!("plugin: taken out of the version of {} that Steam had before", i.name));
    Ok(())
}

/// Gets the plugin to where nothing loads it, whether or not the game is running. The watch takes
/// what a running game keeps out once it closes.
fn withdraw(app: &AppHandle, key: &str, i: &Installed) -> Result<(), Msg> {
    if !is_running(i.game)? {
        return take_out(app, key, i, false);
    }
    let _held = ENABLING.lock();
    VISITS.lock().entry(key.to_string()).or_insert_with(|| (i.clone(), Visit::left()));
    i.place.withdraw(&i.dll, true)
}

fn put_in(app: &AppHandle, i: &Installed) -> Result<scs::Done, Msg> {
    let known = game_files::Known::from_os().map_err(|e| e.to_string())?;
    let settings = game_files::Place::for_dll(&i.dll, known).map_err(|e| e.to_string())?;
    game_files::make_folders(&settings).map_err(|e| e.to_string())?;
    let file = game::path(&i.dll, Path::new(i.game.exe)).map_err(|e| e.to_string())?;
    game::set_headstart_rows(&file, Some(port(i.game)), &app.state::<App>().backend_smoothing()?).map_err(|e| e.to_string())?;
    let done = i.place.set_up(&i.dll)?;
    for (file, why) in &done.skipped {
        applog::line_when_changed(&format!("plugin skipped {}", file.display()), &format!("plugin: HeadStart is not in {}: {why}", file.display()));
    }
    Ok(done)
}

/// Runs `change` with no load and no other write of the game's settings beside it.
fn while_closed<T>(app: &AppHandle, i: &Installed, change: impl FnOnce() -> Result<T, Msg>) -> Result<T, Msg> {
    let held = ENABLING.lock();
    if is_running(i.game)? {
        return Err(msg!("plugin.close_game", game = &i.name));
    }
    let changed = change();
    drop(held);
    // A smoothing change made meanwhile was left to whoever held ENABLING.
    app.state::<App>().write_smoothing();
    changed
}

/// What the game's settings page shows of its plugin.
#[derive(Debug, Serialize)]
pub struct State {
    set_up: bool,
    /// The plugin is where the game, TruckersMP's included, would load it.
    in_game: bool,
    /// The game profiles Play adds HeadStart to.
    profiles: usize,
    /// The controls files HeadStart cannot add itself to.
    skipped: Vec<String>,
}

fn state_of(app: &AppHandle, key: &str, i: &Installed) -> Result<State, Msg> {
    let seen = i.place.look()?;
    Ok(State { set_up: is_set_up(app, key)?, in_game: i.place.is_in(&i.dll)?, profiles: seen.profiles, skipped: seen.skipped.iter().map(|(f, _)| f.display().to_string()).collect() })
}

/// None for a game that takes no plugin, or that no store has installed.
fn state(app: &AppHandle, key: &str) -> Result<Option<State>, Msg> {
    if !is_plugin(key) {
        return Ok(None);
    }
    installed(app, key)?.map(|i| state_of(app, key, &i)).transpose()
}

fn required(app: &AppHandle, key: &str) -> Result<Installed, Msg> {
    let name = catalog_game(app, key)?.name;
    installed(app, key)?.ok_or_else(|| msg!("play.not_installed", game = name))
}

async fn blocking<T: Send + 'static>(app: AppHandle, f: impl FnOnce(&AppHandle) -> Result<T, Msg> + Send + 'static) -> Result<T, Msg> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || f(&app)).await.map_err(|e| e.to_string())?
}

#[tauri::command]
pub async fn plugin_state(app: AppHandle, key: String) -> Result<Option<State>, Msg> {
    blocking(app, move |app| state(app, &key)).await
}

/// Has Play put the plugin in the game from now on, and `slip_in` any other
/// start, one already under way included.
#[tauri::command]
pub async fn plugin_set_up(app: AppHandle, key: String) -> Result<State, Msg> {
    blocking(app, move |app| {
        let i = required(app, &key)?;
        // A window left up from before the game was set up can ask again.
        if is_set_up(app, &key)? {
            return state_of(app, &key, &i);
        }
        app.state::<App>().change_settings(&Edit::Set { setting: Setting::PluginGame(key.clone()) }).map_err(|e| e.message)?;
        applog::line(&format!("plugin: the player set {} up", i.name));
        for (pid, _) in scs::running().map_err(|e| e.to_string())?.iter().filter(|(_, g)| *g == i.game) {
            look_anew(*pid, &mut app.state::<App>().auto_done.lock());
        }
        state_of(app, &key, &i)
    })
    .await
}

#[tauri::command]
pub async fn plugin_take_out(app: AppHandle, key: String) -> Result<State, Msg> {
    blocking(app, move |app| {
        let i = required(app, &key)?;
        // First, so that a removal that fails still keeps Play from putting it in again.
        app.state::<App>().change_settings(&Edit::Reset { key: Key::PluginGame { game: key.clone() } }).map_err(|e| e.message)?;
        applog::line(&format!("plugin: the player removed it from {}", i.name));
        withdraw(app, &key, &i)?;
        #[cfg(not(windows))]
        clear_other(app, &key)?;
        state_of(app, &key, &i)
    })
    .await
}

/// Play's start of a game that takes the plugin: refused until the player has set the game up,
/// and with the plugin put in first.
pub fn before_play(app: &AppHandle, key: &str) -> Result<(), Msg> {
    if !is_plugin(key) {
        return Ok(());
    }
    let i = required(app, key)?;
    let allowed = || if is_set_up(app, key)? { Ok(()) } else { Err(msg!("plugin.needed", game = &i.name)) };
    allowed()?;
    // Play of a game already running brings its window up.
    if is_running(i.game)? {
        return Ok(());
    }
    let put = while_closed(app, &i, || {
        allowed()?;
        if updating() {
            return Err(msg!("enable.updating"));
        }
        // Before the plugin goes in and before the look at QUITTING, so that `stop` finds it.
        VISITS.lock().insert(key.to_string(), (i.clone(), Visit::played(Instant::now())));
        if QUITTING.load(Ordering::SeqCst) {
            return Err("HeadStart is quitting".into());
        }
        put_in(app, &i).inspect_err(|_| not_started(key))
    })?;
    applog::line(&format!("plugin: put in {} for Play, with {} game profiles", i.name, put.profiles));
    Ok(())
}

/// Play's start of a game without head tracking: a plugin still in it from the last run comes out.
pub fn before_play_without(app: &AppHandle, key: &str) -> Result<(), Msg> {
    if !is_plugin(key) {
        return Ok(());
    }
    let i = required(app, key)?;
    if i.place.is_in(&i.dll)? { withdraw(app, key, &i) } else { Ok(()) }
}

/// Play's start of the game failed, so the watch takes the plugin out at once.
pub fn not_started(key: &str) {
    if let Some((_, visit)) = VISITS.lock().get_mut(key) {
        *visit = Visit::left();
    }
}

/// Every game has been looked at for a plugin left in it.
static FOUND_LEFT: AtomicBool = AtomicBool::new(false);

/// Finds what a HeadStart that stopped left in the games, for the watch to take out. A game that
/// could not be looked at is looked at again next time, as is one the player set up that no store
/// has now, while `wait_for_drives`: its drive may not be there yet.
fn find_left(app: &AppHandle, wait_for_drives: bool) {
    let listed = match backends(app) {
        Ok(b) => b,
        Err(e) => return applog::line_when_changed("plugin left", &format!("plugin: the backends could not be read, so no game was looked at: {e}")),
    };
    FOUND_LEFT.store(true, Ordering::Relaxed);
    let Some(backend) = listed.list.iter().find(|b| b.name == scs::BACKEND) else { return };
    for g in backend.profiles.iter().filter(|g| g.prerelease.is_none() || PRERELEASE_SHOWN) {
        let key = format!("{}/{}", scs::BACKEND, g.name);
        let found = installed(app, &key).and_then(|i| {
            let Some(i) = i else {
                if wait_for_drives && is_set_up(app, &key)? {
                    FOUND_LEFT.store(false, Ordering::Relaxed);
                }
                return Ok(());
            };
            // Under the lock Play puts the plugin in with, so what it has just put in is not taken for left.
            let _held = ENABLING.lock();
            if i.place.holds_any(&i.dll)? {
                VISITS.lock().entry(key.clone()).or_insert((i, Visit::left()));
            }
            Ok(())
        });
        if let Err(e) = found {
            FOUND_LEFT.store(false, Ordering::Relaxed);
            applog::line_when_changed(&format!("plugin left {key}"), &format!("plugin: {} could not be looked at: {e}", g.name));
        }
        #[cfg(not(windows))]
        if let Err(e) = clear_other(app, &key) {
            FOUND_LEFT.store(false, Ordering::Relaxed);
            applog::line_when_changed(&format!("plugin left before {key}"), &format!("plugin: the version of {} that Steam had before could not be looked at: {e}", g.name));
        }
    }
}

/// Moves the plugin aside in each game that has loaded it, and takes it out of each that is done
/// with it. What fails is tried again.
fn look(app: &AppHandle) {
    if VISITS.lock().is_empty() {
        return;
    }
    let running = match scs::running() {
        Ok(r) => r,
        Err(e) => return applog::line_when_changed("plugin watch", &format!("plugin: the running games could not be read: {e}")),
    };
    let held: Vec<Installed> = VISITS.lock().values().map(|(i, _)| i.clone()).collect();
    for (pid, i) in running.iter().filter_map(|(pid, g)| Some((*pid, held.iter().find(|i| i.game == *g)?))) {
        let aside = || -> Result<(), Msg> {
            if i.place.is_in(&i.dll)? && scs::plugin_in(pid).map_err(|e| e.to_string())? != scs::Plugin::Out {
                i.place.set_aside(&i.dll)?;
                applog::line(&format!("plugin: {} is running, so the plugin was moved to where nothing else loads it", i.name));
            }
            Ok(())
        };
        if let Err(e) = aside() {
            applog::line_when_changed(&format!("plugin aside in {pid}"), &format!("plugin: it could not be moved aside in {}: {e}", i.name));
        }
    }
    let now = Instant::now();
    let over: Vec<(String, Installed)> = VISITS
        .lock()
        .iter_mut()
        .filter_map(|(key, (i, visit))| visit.is_over(running.iter().any(|(_, g)| *g == i.game), now).then(|| (key.clone(), i.clone())))
        .collect();
    for (key, i) in over {
        if let Err(e) = take_out(app, &key, &i, true) {
            applog::line_when_changed(&format!("plugin out of {key}"), &format!("plugin: it could not be taken out of {}: {e}", i.name));
        }
    }
}

/// Starts the watch that takes the plugin out of the games. The stores' records are read behind
/// the window coming up.
pub fn start(app: &AppHandle) -> std::io::Result<()> {
    let app = app.clone();
    std::thread::Builder::new().name("plugin-games".into()).spawn(move || {
        std::thread::sleep(Duration::from_secs(5));
        for minute in 0u64.. {
            if !FOUND_LEFT.load(Ordering::Relaxed) {
                find_left(&app, minute < 10);
            }
            for _ in 0..30 {
                look(&app);
                std::thread::sleep(Duration::from_secs(2));
            }
        }
    })?;
    Ok(())
}

/// As HeadStart quits. What stays in a running game, the next HeadStart takes out.
pub fn stop(app: &AppHandle) {
    QUITTING.store(true, Ordering::SeqCst);
    clear(app);
}

/// Gets the plugin out of every game, or aside in one that is running.
pub fn clear(app: &AppHandle) {
    let left: Vec<(String, Installed)> = VISITS.lock().iter().map(|(k, (i, _))| (k.clone(), i.clone())).collect();
    for (key, i) in left {
        if let Err(e) = withdraw(app, &key, &i) {
            applog::line(&format!("plugin: it stays in {} as HeadStart quits: {e}", i.name));
        }
    }
}

/// For a game that loads the backend at `dll` itself: On once the plugin is in it, Waiting while
/// the game has still to load it, and why not when the game is not set up. None for the others,
/// which HeadStart loads into. Where the game stands is on its page too.
pub fn join(app: &AppHandle, dll: &Path, pid: u32) -> Result<Option<Load>, Msg> {
    if plugin_dll(app)?.as_deref() != Some(dll) {
        return Ok(None);
    }
    // Its page says where it stands once `slip_in` is done with it.
    if is_held(pid) {
        return Ok(Some(Load::Waiting(msg!("plugin.waiting"))));
    }
    let stands = stand(app, dll, pid);
    let note = match &stands {
        Ok(Load::On(_)) => unread(pid)?.unwrap_or_else(|| msg!("auto.on")),
        Ok(Load::Waiting(why)) | Err(why) => why.clone(),
    };
    app.state::<App>().auto_done.lock().insert(pid, Some(note));
    stands.map(Some)
}

/// Why the game in `pid` may not read the plugin it has loaded.
fn unread(pid: u32) -> Result<Option<Msg>, Msg> {
    let game = scs::running().map_err(|e| e.to_string())?.into_iter().find(|(p, _)| *p == pid).map(|(_, g)| g);
    let place = VISITS.lock().values().find(|(i, _)| Some(i.game) == game).map(|(i, _)| i.place.clone());
    let (Some(game), Some(place)) = (game, place) else { return Ok(None) };
    Ok(place.unread()?.map(|why| match why {
        scs::Unread::NoControls => msg!("plugin.no_controls", game = game.name()),
        scs::Unread::NotUnderstood(file) => msg!("plugin.controls_unread", file = file.display().to_string()),
    }))
}

fn stand(app: &AppHandle, dll: &Path, pid: u32) -> Result<Load, Msg> {
    let state = app.state::<App>();
    let known = state.relays.lock().get(&pid).map(|r| r.port);
    let plugin = match (scs::plugin_in(pid), known) {
        (Ok(plugin), _) => plugin,
        // A module list can fail to read while the game loads one: it is read again next time.
        (Err(_), Some(port)) => return Ok(Load::On(port)),
        (Err(e), None) => return Err(e.to_string().into()),
    };
    if let scs::Plugin::Refused(why) = plugin {
        let dropped = state.relays.lock().remove(&pid).is_some();
        if dropped {
            state.reconcile();
            applog::line(&format!("plugin: TruckersMP is in process {pid}, so the tracker is no longer passed on to it"));
        }
        return Err(why);
    }
    if let Some(port) = known {
        return Ok(Load::On(port));
    }
    let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
    let beside = scs::is_beside(pid, &exe, dll)?;
    // The plugin reads its settings once the player has answered the game's question about plugins.
    #[cfg(target_os = "linux")]
    if beside || plugin == scs::Plugin::In {
        headstart_core::sandbox::make_reachable(pid)?;
    }
    if plugin == scs::Plugin::In {
        let relay = crate::games::relay_of(pid, &exe)?.ok_or_else(|| format!("the settings file of {} gives no port", exe.display()))?;
        let port = relay.port;
        state.relays.lock().insert(pid, relay);
        state.reconcile();
        applog::line(&format!("plugin: passing the tracker on to process {pid} on port {port}"));
        return Ok(Load::On(port));
    }
    if beside {
        return Ok(Load::Waiting(msg!("plugin.waiting")));
    }
    let Some(game) = exe.file_name().and_then(|n| scs::game_of(&n.to_string_lossy())) else {
        return Err(format!("{} is not a game that takes the plugin", exe.display()).into());
    };
    if is_set_up(app, &format!("{}/{}", scs::BACKEND, game.name()))? {
        // The game may have loaded the plugin, and the watch moved it, since the modules were read.
        if scs::plugin_in(pid).map_err(|e| e.to_string())? != scs::Plugin::Out {
            return Ok(Load::Waiting(msg!("plugin.waiting")));
        }
        return Err(msg!("plugin.not_played", game = game.name()));
    }
    Err(msg!("plugin.needed", game = game.name()))
}

/// How long a game started some other way is in front before HeadStart offers to set it up or to
/// restart it. Short, so that the answer can come before the game has loaded, and because a game
/// that stops answering for 5 s as it loads has Windows' own window in front in its place, which
/// starts the wait over. TruckersMP is in a game before it has a window (`arrival`), so it is seen
/// by then where TruckersMP started the game.
const OFFER_WAIT: Duration = Duration::from_secs(2);

/// How long the player has to answer what the game asks as it closes before HeadStart takes it
/// that they play on.
const QUIT_WAIT: Duration = Duration::from_secs(60);

/// Where a running game stands with the offer.
#[derive(Default)]
struct Offer {
    /// Since when the game has been in front.
    front: Option<Instant>,
    /// The offer was made in this run, or the player has answered it some other way.
    settled: bool,
}

/// What to do about a game the offer is due in.
#[derive(Debug, PartialEq, Eq)]
enum Next {
    /// HeadStart turns nothing on by itself now, which the player can change.
    Wait,
    Settle,
    Show(Fix),
}

impl Offer {
    fn is_due(&mut self, in_front: bool, now: Instant) -> bool {
        self.front = if in_front { self.front.or(Some(now)) } else { None };
        !self.settled && self.front.is_some_and(|since| now.duration_since(since) >= OFFER_WAIT)
    }
}

fn next(auto_runs: bool, set_up: bool, stands: &scs::Plugin) -> Next {
    match stands {
        // One with TruckersMP in it has that on its page.
        scs::Plugin::In | scs::Plugin::Refused(_) => Next::Settle,
        scs::Plugin::Out if !auto_runs => Next::Wait,
        scs::Plugin::Out => Next::Show(if set_up { Fix::Restart } else { Fix::SetUp }),
    }
}

/// The running games `slip_in` has been started for, by process: true while it still holds the
/// game, when nothing else says where the game stands or offers anything in front of it.
static ARRIVED: Mutex<BTreeMap<u32, bool>> = Mutex::new(BTreeMap::new());

/// How often a game that has just started is looked at.
const LOOK_EVERY: Duration = Duration::from_millis(250);
/// How long a game has to open its window.
const WINDOW_WAIT: Duration = Duration::from_secs(60);
/// How long after it takes up a game profile a game has loaded its plugins: 0.4 to 0.6 s, as its
/// log had it on one PC, and far longer here for a slower one.
const PLUGINS_WAIT: Duration = Duration::from_secs(30);
/// How old a game may be and still count as starting while its log shows no game profile taken up.
/// Past this the log may be somewhere else, or worded another way, and the game in play.
const STARTING: Duration = Duration::from_secs(2 * 60);
/// How long the player has to choose a game profile before HeadStart takes the plugin back.
const PROFILE_WAIT: Duration = Duration::from_secs(10 * 60);
/// The youngest a game takes up a game profile, which is 4 s in at the soonest seen: a log that
/// says so sooner is the last run's, not yet begun anew.
const LOG_BEGUN: Duration = Duration::from_secs(3);

/// Puts the plugin in each game the player set up that has just started some other way than with
/// Play, while Auto inject is on. The games load their plugins only once they have taken up a game
/// profile, seconds in, so one that starts from Steam has head tracking with no restart.
fn greet(app: &AppHandle, dll: &Path, running: &[(u32, &'static scs::Game)]) {
    let new: Vec<_> = {
        let mut arrived = ARRIVED.lock();
        arrived.retain(|pid, _| running.iter().any(|(r, _)| r == pid));
        let new: Vec<_> = running.iter().copied().filter(|(pid, _)| !arrived.contains_key(pid)).collect();
        arrived.extend(new.iter().map(|(pid, _)| (*pid, true)));
        new
    };
    for (pid, game) in new {
        let (app, dll) = (app.clone(), dll.to_path_buf());
        let spawned = std::thread::Builder::new().name("plugin-slip-in".into()).spawn(move || {
            let put = slip_in(&app, &dll, pid, game);
            let_go(pid);
            match put {
                Ok(Some((i, late))) => {
                    if (late || missed(pid, &i)) && take_back(pid, &i) {
                        offer_restart(&app, pid, i);
                    }
                }
                Ok(None) => {}
                Err(e) => applog::line(&format!("plugin: it could not be put in {} (process {pid}) as it started: {e}", game.name())),
            }
        });
        if let Err(e) = spawned {
            let_go(pid);
            applog::line(&format!("plugin: the thread that puts it in {} as it starts could not be started: {e}", game.name()));
        }
    }
}

/// Has the game in `pid`, set up while it runs, looked at as one that has just started: the plugin
/// goes in if the game is still to read its plugins, and a restart is offered if not.
fn look_anew(pid: u32, notes: &mut BTreeMap<u32, Option<Msg>>) {
    if notes.get(&pid).is_some_and(|n| n.as_ref().is_some_and(|n| n.key == "plugin.needed")) {
        notes.remove(&pid);
    }
    OFFERS.lock().remove(&pid);
    ARRIVED.lock().remove(&pid);
}

/// Whether `slip_in` still holds the game, so nothing else is to say where it stands.
pub fn is_held(pid: u32) -> bool {
    ARRIVED.lock().get(&pid) == Some(&true)
}

fn let_go(pid: u32) {
    if let Some(held) = ARRIVED.lock().get_mut(&pid) {
        *held = false;
    }
}

/// What to do about a game that has just started, as its process shows.
#[derive(Debug, PartialEq, Eq)]
enum Arrival {
    /// TruckersMP may be on its way in.
    Wait,
    Leave,
    PutIn,
}

/// TruckersMP is in a game before the game's own code runs (`engine::truckersmp_in`), so one with
/// a window has it by then or not at all. The games' Linux version cannot load it.
fn arrival(stands: &scs::Plugin, takes_truckersmp: bool, has_window: impl FnOnce() -> bool) -> Arrival {
    match stands {
        scs::Plugin::In | scs::Plugin::Refused(_) => Arrival::Leave,
        scs::Plugin::Out if takes_truckersmp && !has_window() => Arrival::Wait,
        scs::Plugin::Out => Arrival::PutIn,
    }
}

fn has_window(pid: u32) -> bool {
    process::list_windowed().is_ok_and(|l| l.iter().any(|w| w.pid == pid))
}

/// Puts the plugin in the game in `pid` if it is still to read its plugins, and says whether the
/// game took up a game profile meanwhile, so may have read its controls without HeadStart's. None
/// when it was left as it is.
fn slip_in(app: &AppHandle, dll: &Path, pid: u32, game: &'static scs::Game) -> Result<Option<(Installed, bool)>, Msg> {
    let state = app.state::<App>();
    let key = key_of(game);
    let wanted = || Ok::<_, Msg>(is_set_up(app, &key)? && state.settings_with(|f| f.auto_on())? && !state.tracker.lock().stopped);
    if !wanted()? {
        return Ok(None);
    }
    #[cfg(windows)]
    let build = Build::Windows;
    #[cfg(not(windows))]
    let build = process::build(pid);
    let since = Instant::now();
    loop {
        // A module list can fail to read while the game loads one.
        let now = scs::plugin_in(pid).map_or(Arrival::Wait, |stands| arrival(&stands, build == Build::Windows, || has_window(pid)));
        match now {
            Arrival::Leave => return Ok(None),
            Arrival::PutIn => break,
            Arrival::Wait if since.elapsed() >= WINDOW_WAIT || process::wait_exit(pid, Duration::ZERO).map_err(|e| e.to_string())? => return Ok(None),
            Arrival::Wait => std::thread::sleep(LOOK_EVERY),
        }
    }
    let Some(profile) = profile_of(app, game)? else { return Ok(None) };
    let i = required(app, &key)?;
    // The copy that runs may not be the one Steam has installed now.
    if i.dll != build.plugin(dll) {
        return Ok(None);
    }
    let age = || process::age(pid).map_err(|e| Msg::from(e.to_string()));
    while age()? < LOG_BEGUN && i.place.profile_taken_up(age()?)?.is_some() {
        std::thread::sleep(LOOK_EVERY);
    }
    let (put, late) = {
        let _held = ENABLING.lock();
        // Play has put it in already, or started the game without it because the player said so. A
        // game may start itself again, so any start soon after Play's counts as Play's.
        let by_play = {
            let (plays, now) = (state.plays.lock(), Instant::now());
            plays.started(&profile, now) || plays.started_process(&profile, age()?, now)
        };
        if by_play || i.place.is_in(&i.dll)? {
            return Ok(None);
        }
        if !wanted()? || updating() || age()? >= STARTING || i.place.profile_taken_up(age()?)?.is_some() {
            return Ok(None);
        }
        // Before the look at QUITTING, so that `stop` finds it.
        VISITS.lock().insert(key.clone(), (i.clone(), Visit::played(Instant::now())));
        if QUITTING.load(Ordering::SeqCst) {
            return Ok(None);
        }
        let put = put_in(app, &i)?;
        if matches!(scs::plugin_in(pid), Ok(scs::Plugin::Refused(_))) {
            i.place.withdraw(&i.dll, true)?;
            return Ok(None);
        }
        (put, i.place.profile_taken_up(age()?)?.is_some())
    };
    // Whatever was said of the game before no longer holds.
    state.auto_done.lock().remove(&pid);
    // A smoothing change made meanwhile was left to whoever held ENABLING.
    state.write_smoothing();
    applog::line(&format!("plugin: put in {} (process {pid}) as it started, with {} game profiles", i.name, put.profiles));
    Ok(Some((i, late)))
}

/// Gets the plugin to where nothing loads it, however often that takes. False when the game closed
/// first: the watch takes the plugin out then.
fn take_back(pid: u32, i: &Installed) -> bool {
    loop {
        let moved = {
            let _held = ENABLING.lock();
            i.place.withdraw(&i.dll, true)
        };
        match moved {
            Ok(()) => return true,
            Err(e) => applog::line_when_changed(&format!("plugin back from {pid}"), &format!("plugin: it could not be moved aside in {}: {e}", i.name)),
        }
        if process::wait_exit(pid, Duration::from_secs(1)).unwrap_or(false) {
            return false;
        }
    }
}

fn offer_restart(app: &AppHandle, pid: u32, i: Installed) {
    applog::line(&format!("plugin: {} (process {pid}) took up its game profile without the plugin, so it needs a restart for head tracking", i.name));
    let profile = match profile_of(app, i.game) {
        Ok(p) => p,
        Err(e) => return applog::line(&format!("plugin: the restart of {} was not offered: {e}", i.name)),
    };
    settle_offer(pid);
    app.state::<App>().auto_done.lock().insert(pid, Some(msg!("plugin.not_played", game = &i.name)));
    if let Some(profile) = profile {
        auto::tell(app, pid, Fixable { game: i.name, profile, key: key_of(i.game), fix: Fix::Restart });
    }
}

/// Waits until the game has loaded the plugin or closed (false), or has gone past where it loads
/// its plugins without it.
fn missed(pid: u32, i: &Installed) -> bool {
    let since = Instant::now();
    let mut past: Option<Instant> = None;
    // What cannot be read is read again next time.
    loop {
        match process::wait_exit(pid, Duration::from_secs(1)) {
            Ok(true) => return false,
            Ok(false) => {}
            Err(_) => std::thread::sleep(Duration::from_secs(1)),
        }
        // The watch moves it aside once the game has it, and a player may remove it.
        if matches!(i.place.is_in(&i.dll), Ok(false)) || matches!(scs::plugin_in(pid), Ok(scs::Plugin::In | scs::Plugin::Refused(_))) {
            return false;
        }
        let taken_up = process::age(pid).map_err(|e| Msg::from(e.to_string())).and_then(|age| i.place.profile_taken_up(age));
        match taken_up {
            Ok(Some(scs::Loaded::Yes)) => return false,
            Ok(Some(scs::Loaded::NotYet)) if past.get_or_insert_with(Instant::now).elapsed() >= PLUGINS_WAIT => return true,
            Ok(_) => {}
            Err(e) => applog::line_when_changed(&format!("plugin log {pid}"), &format!("plugin: how far {} has started could not be read: {e}", i.name)),
        }
        if past.is_none() && since.elapsed() >= PROFILE_WAIT {
            return true;
        }
    }
}

fn key_of(game: &scs::Game) -> String {
    format!("{}/{}", scs::BACKEND, game.name())
}

/// The game's HeadStart profile.
fn profile_of(app: &AppHandle, game: &scs::Game) -> Result<Option<PathBuf>, String> {
    Ok(backends(app)?.list.iter().find(|b| b.name == scs::BACKEND).and_then(|b| b.profiles.iter().find(|p| p.name == game.name()).map(|p| p.path.clone())))
}

/// The running games that take the plugin, by process.
static OFFERS: Mutex<BTreeMap<u32, Offer>> = Mutex::new(BTreeMap::new());

/// Makes no offer in this run of the game: the player has answered.
pub fn settle_offer(pid: u32) {
    OFFERS.lock().entry(pid).or_default().settled = true;
}

/// Offers in front of a game started without the plugin to set it up, or to restart it with the
/// plugin in where it is set up, once per run, as Auto inject says why it left a game alone.
fn offer(app: &AppHandle, dll: &Path, running: &[(u32, &'static scs::Game)]) -> Result<(), Msg> {
    let running = running.iter().map(|&(pid, game)| {
        let key = key_of(game);
        let set_up = is_set_up(app, &key)?;
        Ok((pid, game, key, set_up))
    });
    let running = running.collect::<Result<Vec<_>, Msg>>()?;
    let due: Vec<_> = {
        let mut offers = OFFERS.lock();
        offers.retain(|pid, _| running.iter().any(|(r, ..)| r == pid));
        let (front, now) = (process::foreground_pid(), Instant::now());
        running
            .into_iter()
            .filter(|(pid, ..)| offers.entry(*pid).or_default().is_due(front == Some(*pid), now))
            .collect()
    };
    let state = app.state::<App>();
    for (pid, game, key, set_up) in due {
        let auto_runs = state.settings_with(|f| f.auto_on())? && !state.tracker.lock().stopped;
        let stands = scs::plugin_in(pid).map_err(|e| e.to_string())?;
        let next = next(auto_runs, set_up, &stands);
        if next == Next::Wait {
            continue;
        }
        settle_offer(pid);
        if let Next::Show(fix) = &next {
            applog::line(&format!("plugin: {} (process {pid}) is in front without the plugin, so the player is due the offer {fix:?}", game.name()));
        }
        if stands != scs::Plugin::Out {
            // The game's page says so in place of asking for the plugin.
            let _ = join(app, dll, pid);
        }
        let Next::Show(fix) = next else { continue };
        if let Some(profile) = profile_of(app, game)? {
            auto::tell(app, pid, Fixable { game: game.name().to_string(), profile, key, fix });
        }
    }
    Ok(())
}

/// Restarts the game `key`, which is in `pid`, as Play does, once the player says yes to the window
/// in front of it.
pub fn restart_on_yes(app: &AppHandle, pid: u32, name: String, key: String, heard: mpsc::Receiver<bool>) -> Result<(), String> {
    let app = app.clone();
    std::thread::Builder::new()
        .name("plugin-restart".into())
        .spawn(move || {
            // Closed unanswered when the game closed first.
            if heard.recv() != Ok(true) {
                return;
            }
            if let Err(why) = restart(&app, pid, &name, &key) {
                applog::line(&format!("plugin: {name} was not restarted with head tracking: {why}"));
                app.state::<App>().plays.lock().not_started(key, name, why);
                tray::show(&app);
                new_games::open_games_page(&app);
            }
        })
        .map(|_| ())
        .map_err(|e| format!("starting the thread that waits for the answer: {e}"))
}

/// The game is asked to close, never ended, so it can ask the player about an unsaved game.
fn restart(app: &AppHandle, pid: u32, name: &str, key: &str) -> Result<(), Msg> {
    app.state::<App>().ready()?;
    // What would keep Play from starting it again is found while the game still runs.
    required(app, key)?;
    if !is_set_up(app, key)? {
        return Err(msg!("plugin.needed", game = name));
    }
    if updating() {
        return Err(msg!("enable.updating"));
    }
    // TruckersMP can have come up since the window did.
    if let scs::Plugin::Refused(why) = scs::plugin_in(pid).map_err(|e| e.to_string())? {
        return Err(why);
    }
    let asked = process::request_close(pid).map_err(|e| msg!("oldmod.rust.not_asked", game = name).because(e))?;
    if asked == 0 {
        return Err(msg!("oldmod.rust.not_asked", game = name).because("it has no window"));
    }
    applog::line(&format!("plugin: asked {name} (process {pid}) to close, to start it again with head tracking"));
    // Play puts no plugin in while the game is listed, which one that has just exited can be.
    let until = Instant::now() + QUIT_WAIT;
    loop {
        let running = scs::running().map_err(|e| e.to_string())?;
        if !running.iter().any(|(p, _)| *p == pid) {
            break;
        }
        if Instant::now() >= until {
            // Said on the Games page only: the player may have told the game to stay open.
            let seconds = QUIT_WAIT.as_secs().to_string();
            applog::line(&format!("plugin: {name} was still running {seconds} s later, so it is left as it is"));
            app.state::<App>().plays.lock().not_started(key.to_string(), name.to_string(), msg!("plugin.restart.still_open", game = name, seconds = seconds));
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(250));
    }
    if QUITTING.load(Ordering::SeqCst) {
        return Ok(());
    }
    launch::start(app, key, true, (false, false))
}

/// Joins each running game that has loaded the plugin, and puts on the page of one that has not
/// where it stands, whether or not Auto inject is on: Play is what turned head tracking on in it.
pub fn join_running(app: &AppHandle) {
    let joined = || -> Result<(), Msg> {
        let Some(dll) = plugin_dll(app)? else { return Ok(()) };
        let mut running = scs::running().map_err(|e| e.to_string())?;
        greet(app, &dll, &running);
        running.retain(|(pid, _)| !is_held(*pid));
        for (pid, _) in &running {
            let pid = *pid;
            // These hold until the game closes: it reads its plugins only as it starts.
            let settled = app.state::<App>().auto_done.lock().get(&pid).is_some_and(|n| {
                n.as_ref().is_some_and(|n| matches!(n.key, "plugin.needed" | "plugin.not_played" | "guard.refused.truckersmp"))
            });
            if !settled {
                // Why it did not go on is on the game's page. A game that has the plugin, or is
                // still to load it, was started with Play, and is offered nothing even if it lets
                // the plugin go.
                if let Ok(Some(_)) = join(app, &dll, pid) {
                    settle_offer(pid);
                }
            }
        }
        offer(app, &dll, &running)?;
        Ok(())
    };
    if let Err(e) = joined() {
        applog::line_when_changed("plugin join", &format!("plugin: the running games could not be joined: {e}"));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn each_plugin_game_has_ports_of_its_own() {
        let mut next = PORTS.start;
        for g in scs::GAMES {
            assert_eq!(port(g), next, "{}", g.exe);
            next += PLAYERS as u16;
        }
        assert!(next <= PORTS.end);
    }

    #[test]
    fn the_plugin_comes_out_once_the_game_has_closed() {
        let t = Instant::now();
        let mut v = Visit::played(t);
        assert!(!v.is_over(false, t + START_WAIT - Duration::from_secs(1)), "the game is still to come up");
        assert!(!v.is_over(true, t + START_WAIT));
        // It starts itself again.
        assert!(!v.is_over(false, t + START_WAIT + Duration::from_secs(1)));
        assert!(!v.is_over(true, t + START_WAIT + Duration::from_secs(3)));
        let closed = t + START_WAIT + Duration::from_secs(3600);
        assert!(!v.is_over(false, closed));
        assert!(!v.is_over(false, closed + CLOSE_WAIT - Duration::from_millis(1)));
        assert!(v.is_over(false, closed + CLOSE_WAIT));
        assert!(v.is_over(false, closed + CLOSE_WAIT + Duration::from_secs(2)), "one that failed to come out is tried again");
    }

    #[test]
    fn the_plugin_comes_out_when_the_game_never_starts() {
        let t = Instant::now();
        assert!(Visit::played(t).is_over(false, t + START_WAIT));
    }

    #[test]
    fn a_plugin_left_in_comes_out_at_once_or_when_the_game_closes() {
        let t = Instant::now();
        assert!(Visit::left().is_over(false, t));
        let mut v = Visit::left();
        assert!(!v.is_over(true, t));
        assert!(!v.is_over(false, t + Duration::from_secs(2)));
        assert!(v.is_over(false, t + Duration::from_secs(2) + CLOSE_WAIT));
    }

    #[test]
    fn the_offer_is_due_once_the_game_has_been_in_front_a_while() {
        let t = Instant::now();
        let mut o = Offer::default();
        assert!(!o.is_due(true, t) && !o.is_due(true, t + OFFER_WAIT - Duration::from_secs(1)));
        assert!(!o.is_due(false, t + OFFER_WAIT), "it is in the background");
        assert!(!o.is_due(true, t + OFFER_WAIT * 2), "the wait starts over");
        assert!(o.is_due(true, t + OFFER_WAIT * 3));
        o.settled = true;
        assert!(!o.is_due(true, t + OFFER_WAIT * 9), "once per run");
    }

    #[test]
    fn the_offer_comes_up_before_a_game_that_hangs_as_it_loads_loses_the_front() {
        // ATS, 2026-12-22: in front from 2.7 s, hung from 2.9 s, so Windows' window took its place
        // about 5 s later, and it was closed at 26 s with a 20 s wait started over.
        let t = Instant::now();
        let mut o = Offer::default();
        assert!(!o.is_due(true, t));
        assert!((1..5).any(|s| o.is_due(true, t + Duration::from_secs(s))));
    }

    #[test]
    fn a_game_set_up_while_it_runs_is_looked_at_again() {
        let pid = u32::MAX - 1;
        let mut notes = BTreeMap::from([(pid, Some(msg!("plugin.needed", game = "ATS")))]);
        ARRIVED.lock().insert(pid, false);
        settle_offer(pid);
        look_anew(pid, &mut notes);
        assert!(notes.is_empty() && !ARRIVED.lock().contains_key(&pid) && !OFFERS.lock().contains_key(&pid));
        notes.insert(pid, Some(msg!("guard.refused.truckersmp")));
        look_anew(pid, &mut notes);
        assert_eq!(notes[&pid], Some(msg!("guard.refused.truckersmp")), "TruckersMP stays in it until it closes");
    }

    #[test]
    fn a_game_started_without_the_plugin_is_offered_it_but_never_beside_truckersmp() {
        use scs::Plugin::{In, Out, Refused};
        for auto_runs in [true, false] {
            for set_up in [true, false] {
                assert_eq!(next(auto_runs, set_up, &Refused(msg!("guard.refused.truckersmp"))), Next::Settle);
                assert_eq!(next(auto_runs, set_up, &In), Next::Settle);
            }
        }
        assert_eq!(next(true, false, &Out), Next::Show(Fix::SetUp));
        assert_eq!(next(true, true, &Out), Next::Show(Fix::Restart));
        for set_up in [true, false] {
            assert_eq!(next(false, set_up, &Out), Next::Wait, "Auto inject is off, or tracking stopped");
        }
    }

    #[test]
    fn the_plugin_goes_in_a_starting_game_only_once_truckersmp_would_be_in_it() {
        use scs::Plugin::{In, Out, Refused};
        for window in [true, false] {
            assert_eq!(arrival(&Refused(msg!("guard.refused.truckersmp")), true, || window), Arrival::Leave);
            assert_eq!(arrival(&In, true, || window), Arrival::Leave);
            assert_eq!(arrival(&Out, false, || window), Arrival::PutIn, "the Linux version");
        }
        assert_eq!(arrival(&Out, true, || false), Arrival::Wait);
        assert_eq!(arrival(&Out, true, || true), Arrival::PutIn);
    }

    #[test]
    fn a_start_without_head_tracking_is_offered_nothing_however_long_it_runs() {
        let pid = u32::MAX;
        settle_offer(pid);
        let t = Instant::now();
        let mut offers = OFFERS.lock();
        let o = offers.get_mut(&pid).unwrap();
        o.is_due(true, t);
        assert!(!o.is_due(true, t + Duration::from_secs(3600)));
    }

    #[test]
    fn only_the_plugin_backend_s_games_take_the_plugin() {
        assert!(is_plugin("prism3d/Euro Truck Simulator 2"));
        assert!(!is_plugin("unreal/Prism3d"));
        assert!(!is_plugin("prism3d"));
    }
}
