// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The running games: what each window's process is, whether Headstart's backend is loaded in
//! it, and what the backend's log says.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};

use headstart_core::backend::{self, Status};
use headstart_core::engine::{self, EngineMatch};
use headstart_core::locale::Msg;
use headstart_core::manifest::{Backend, Backends, EngineInfo, Identity};
use headstart_core::package::Catalog;
use headstart_core::prefs::game;
use headstart_core::profiled::Profiled;
#[cfg(windows)]
use headstart_core::window_place;
use headstart_core::{java, msg, process, stores};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Manager, State};

use crate::packages::Packages;
use crate::relays::Relay;
use crate::{App, PRERELEASE_SHOWN};

/// The backends in use, or why they could not be read. A content release replaces them while
/// Headstart runs (content.rs).
pub struct Loaded(pub Mutex<Result<Arc<Backends>, String>>);

/// The backends in use now. Work that looks at them twice keeps the one it was given: a DLL or
/// a profile of one set is in no other.
pub fn backends(app: &AppHandle) -> Result<Arc<Backends>, String> {
    app.state::<Loaded>().0.lock().clone()
}

/// The backend `dll` belongs to, a DLL `Backends::identify` handed back.
pub fn backend_of<'a>(backends: &'a Backends, dll: &Path) -> &'a Backend {
    backends
        .list
        .iter()
        .find(|b| b.dll.as_deref() == Some(dll) || b.dll_x86.as_deref() == Some(dll))
        .expect("identify hands back a DLL of one of the backends")
}

pub(crate) fn identity_of(app: &AppHandle, pid: u32) -> Result<Identity, String> {
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends(app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    Ok(id)
}

/// Whether a VR headset can show a game.
#[cfg(windows)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum InVr {
    /// It can where 3D works, and that stays so while the game runs.
    Settled(bool),
    /// Its package says so (`package_draws_in_vr`): a while after the game has started, and it takes it back where the
    /// graphics driver turns out not to be up to it.
    AskPackage,
}

#[cfg(windows)]
pub fn in_vr(app: &AppHandle, pid: u32) -> Result<InVr, String> {
    let info = identity_of(app, pid)?.info;
    Ok(if info.packaged { InVr::AskPackage } else { InVr::Settled(info.stereo) })
}

/// Whether the package in the game `pid` says now that it draws for a headset.
#[cfg(windows)]
pub fn package_draws_in_vr(state: &App, pid: u32) -> Result<bool, String> {
    Ok(last_status(state, pid)?.and_then(|r| r.status).is_some_and(|s| draws_for_vr(&s)))
}

#[cfg(windows)]
fn draws_for_vr(status: &backend::Status) -> bool {
    status.features.iter().any(|f| f.name == "vr" && f.off.is_none())
}

/// The DLL of the backend that claims the game in process `pid`.
fn backend_dll_for(app: &AppHandle, pid: u32) -> Result<PathBuf, String> {
    let id = identity_of(app, pid)?;
    id.dll.ok_or_else(|| format!("HeadStart has no backend for {}", id.info.label))
}

#[derive(Clone, Serialize)]
pub struct GameRow {
    #[serde(flatten)]
    process: process::WindowedProcess,
    engine: Option<EngineMatch>,
    info: Option<EngineInfo>,
    probe_error: Option<Msg>,
    backend_loaded: bool,
    /// What Auto head tracking has to say about this game, when anything.
    auto_note: Option<Msg>,
    /// A head-tracking mod's file beside the game, when one is installed.
    installed_mod: Option<String>,
    /// Why this build leaves the game alone: it is a pre-release game (`profiled::parked`).
    parked: Option<Msg>,
    /// What a Java VM's launcher runs (its main class), which tells one Java game from another.
    java_main: Option<String>,
    /// The product name in the executable's version resource.
    product_name: Option<String>,
    /// What sits in the executable's folder, for a profile's `[game] files` to tell builds apart by:
    /// an untested game's only, the one page that reads it.
    files: Vec<String>,
    /// The Steam app id, where an app manifest for the install folder or a steam_appid.txt names one.
    steam: Option<stores::SteamAppId>,
    /// The id of the catalog package that is the game's head tracking, when the catalog has one.
    package: Option<String>,
    #[serde(skip)]
    dll: Option<PathBuf>,
    /// The game has anti-cheat and no profile says how it starts without it: one a backend was
    /// loaded into before its profile was withdrawn, or a game no profile ever named.
    #[serde(skip)]
    unjudged: bool,
}

/// The games list's row for one windowed process. One that cannot be probed or identified
/// keeps its row, with why.
fn game_row(backends: &Backends, catalog: Option<&Catalog>, steam_ids: &SteamIds, started: &dyn Fn(u32) -> Option<Result<(), Msg>>, p: process::WindowedProcess) -> GameRow {
    let unreadable = |p, error: headstart_core::Error| GameRow {
        process: p,
        engine: None,
        info: None,
        probe_error: Some(error.into()),
        backend_loaded: false,
        auto_note: None,
        installed_mod: None,
        parked: None,
        java_main: None,
        product_name: None,
        files: Vec::new(),
        steam: None,
        package: None,
        dll: None,
        unjudged: false,
    };
    let probe = match process::probe(p.pid) {
        Ok(probe) => probe,
        Err(e) => return unreadable(p, e),
    };
    let (id, package) = match backends.identify_packaged(&probe, &process::Live(p.pid), catalog) {
        Ok(id) => id,
        Err(e) => return unreadable(p, e),
    };
    let mut probe_error = probe
        .module_read_error
        .clone()
        .or_else(|| probe.mark_read_error.clone())
        .or_else(|| probe.anticheat_read_error.clone())
        .or_else(|| probe.version_read_error.clone())
        .map(Msg::from);
    let closed = probe.access_denied.then(|| crate::enable::closed_by(&probe, id.info.profile.as_ref(), started(p.pid))).flatten();
    if closed.is_some() {
        probe_error = closed;
    } else if probe.access_denied && id.dll.is_some() {
        probe_error = probe_error.map(|e| msg!("guard.unchecked_admin").because(e));
    }
    let mut java_main = None;
    if probe.module_names.iter().any(|m| m.eq_ignore_ascii_case("jvm.dll")) {
        match java::program_of(p.pid) {
            Ok(main) => java_main = main,
            Err(e) => probe_error = Some(e.into()),
        }
    }
    let mut steam = None;
    if let Some(exe) = &p.exe_path {
        match steam_id_of(steam_ids, p.pid, exe) {
            Ok(id) => steam = id,
            Err(e) => probe_error = Some(e.into()),
        }
    }
    let backend_loaded = backends.any_loaded(&probe.module_names);
    let installed_mod = engine::installed_mod(&probe, &|n| backends.is_ours(n));
    let unjudged = !matches!(id.info.profile, Some(Profiled::Named { .. })) && engine::anticheat_refusal(&probe).is_some();
    // Read only by an untested game's starter profile: any other window's folder is not sent
    // to the window every listing.
    let mut files = if matches!(id.info.profile, Some(Profiled::Untested)) { probe.sibling_names } else { Vec::new() };
    files.sort_by_cached_key(|f| f.to_lowercase());
    GameRow {
        process: p,
        unjudged,
        engine: Some(id.engine),
        parked: id.info.profile.as_ref().and_then(|profile| headstart_core::profiled::parked(profile, PRERELEASE_SHOWN)),
        info: Some(id.info),
        backend_loaded,
        auto_note: None,
        installed_mod,
        probe_error,
        java_main,
        product_name: probe.product_name,
        files,
        steam,
        package: package.map(|e| e.id),
        dll: id.dll,
    }
}

/// Whether the games list shows a row. A program with no window that HeadStart has seen is shown
/// only when it is a game HeadStart supports, or could not be read and so may be one.
fn is_shown(r: &GameRow) -> bool {
    !r.process.window_unseen || r.backend_loaded || r.probe_error.is_some() || r.info.as_ref().is_some_and(|i| i.supported)
}

/// A program that is open and is no game Headstart handles, kept so each listing does not read
/// its modules and folder again.
pub struct Other {
    first_seen: Instant,
    looked: Instant,
    row: GameRow,
}

/// Those programs by process id.
pub type Others = Mutex<BTreeMap<u32, Other>>;

/// A game's engine can show only some time after its window does, so a program is looked at on
/// every listing this long from when it was first seen.
const SETTLES: Duration = Duration::from_secs(30);
/// And this often from then on.
const LOOK_AGAIN: Duration = Duration::from_secs(15);

/// The row for `p`: the one kept, with the window's title as it is now, or a new one from `look`.
/// Only a program that read whole, that no backend claims and that has none loaded, is kept.
fn row_for(others: &Others, p: process::WindowedProcess, now: Instant, look: impl FnOnce(process::WindowedProcess) -> GameRow) -> GameRow {
    let first_seen = match others.lock().get(&p.pid) {
        // (A process id passed on to another program is another program.)
        Some(o) if o.row.process.exe_path == p.exe_path => {
            if now - o.first_seen >= SETTLES && now - o.looked < LOOK_AGAIN {
                return GameRow { process: p, ..o.row.clone() };
            }
            o.first_seen
        }
        _ => now,
    };
    let row = look(p);
    let pid = row.process.pid;
    if row.dll.is_none() && !row.backend_loaded && row.probe_error.is_none() {
        others.lock().insert(pid, Other { first_seen, looked: now, row: row.clone() });
    } else {
        others.lock().remove(&pid);
    }
    row
}

/// The Steam app id found for each process, or that none was, with the executable it was
/// looked up for.
pub type SteamIds = Mutex<BTreeMap<u32, (String, Option<stores::SteamAppId>)>>;

/// The Steam app id of the game in `pid`, read from disk once and then kept for the process:
/// finding it, or finding that no manifest names it, can read every app manifest in a Steam
/// library. A read that fails is tried again on the next listing.
fn steam_id_of(known: &SteamIds, pid: u32, exe: &str) -> Result<Option<stores::SteamAppId>, String> {
    if let Some((found_for, id)) = known.lock().get(&pid) {
        if found_for == exe {
            return Ok(id.clone());
        }
    }
    let id = stores::steam_app_id(Path::new(exe))?;
    known.lock().insert(pid, (exe.to_string(), id.clone()));
    Ok(id)
}

/// The processes Headstart kept something about when a listing of the games began. What it
/// came to keep while the listing ran is newer than the rows, and is not forgotten by them.
pub(crate) struct KeptAtListing {
    relays: Vec<u32>,
    auto_done: Vec<u32>,
    auto_ignored: Vec<u32>,
}

impl KeptAtListing {
    pub(crate) fn of(state: &App) -> KeptAtListing {
        KeptAtListing {
            relays: state.relays.lock().keys().copied().collect(),
            auto_done: state.auto_done.lock().keys().copied().collect(),
            auto_ignored: state.auto_ignored.lock().keys().copied().collect(),
        }
    }
}

/// Forgets what Auto head tracking kept of the processes that have closed, and puts what it has to
/// say about the others in their rows.
fn note_auto(state: &App, known: &KeptAtListing, rows: &mut [GameRow]) {
    let running = |pid: &u32| rows.iter().any(|r| r.process.pid == *pid);
    state.auto_ignored.lock().retain(|pid, _| running(pid) || !known.auto_ignored.contains(pid));
    let mut done = state.auto_done.lock();
    done.retain(|pid, _| running(pid) || !known.auto_done.contains(pid));
    for r in rows.iter_mut() {
        r.auto_note = done.get(&r.process.pid).cloned().flatten();
    }
}

/// Keeps the relays in step with the rows: none for a game that closed, lost the backend
/// or is held back for anti-cheat, and one for each game that had the backend loaded
/// before Headstart held a relay for it. A game whose relay cannot be read keeps its row, with why.
/// One with no row may only have no window for a while, so the headset is told that apart from a
/// game that is to have no relay.
pub(crate) fn follow_relays(state: &App, known: &KeptAtListing, rows: &mut [GameRow]) {
    // Only Play's own games, not stopped, of those a profile names a start without anti-cheat for.
    let cleared: Vec<u32> = state.launched.lock().iter().filter(|(_, l)| l.stopped.is_none()).map(|(pid, _)| *pid).collect();
    let held = |r: &GameRow| {
        let guarded = matches!(r.info.as_ref().and_then(|i| i.profile.as_ref()), Some(Profiled::Named { starts_without_anticheat: true, .. }));
        (guarded || r.unjudged) && !cleared.contains(&r.process.pid)
    };
    let mut relays = state.relays.lock();
    let left_out: Vec<u32> = relays.keys().copied().filter(|pid| !rows.iter().any(|r| r.process.pid == *pid && r.backend_loaded) && known.relays.contains(pid)).collect();
    relays.retain(|pid, _| !left_out.contains(pid));
    // A game enabled before Headstart last started listens on the port its options file
    // held when it loaded; with one copy of that game running, that is the file's port now.
    // A game with anti-cheat that this Headstart did not start, or stopped for anti-cheat, gets
    // nothing passed on.
    let mut stopped: Vec<u32> = rows.iter().filter(|r| held(r)).map(|r| r.process.pid).collect();
    relays.retain(|pid, _| !stopped.contains(pid));
    let mut unread = Vec::new();
    for (at, r) in rows.iter().enumerate().filter(|(_, r)| r.backend_loaded) {
        let vr_full_size = r.info.as_ref().is_some_and(|i| i.vr_full_size);
        let seated = r.info.as_ref().and_then(|i| i.profile.as_ref()).is_some_and(Profiled::seated);
        if let Some(relay) = relays.get_mut(&r.process.pid) {
            // The packages, or the profile, may not have been read when it was made.
            relay.vr_full_size |= vr_full_size;
            relay.seated |= seated;
            continue;
        }
        if held(r) {
            continue;
        }
        let Some(exe) = &r.process.exe_path else { continue };
        match relay_of(r.process.pid, Path::new(exe)) {
            Ok(Some(relay)) => {
                relays.insert(r.process.pid, Relay { vr_full_size, seated, ..relay });
            }
            Ok(None) => stopped.push(r.process.pid),
            Err(e) => unread.push((at, e)),
        }
    }
    {
        let mut headset = state.headset.lock();
        headset.left_out(&left_out);
        for pid in stopped {
            headset.let_go(pid);
        }
    }
    for (at, e) in unread {
        rows[at].probe_error = Some(msg!("error.no_relay").because(e));
    }
}

/// The relay for a game that has a backend loaded, from the port its options file holds. The
/// backend is the one in the game, which the backends in use may no longer have. None beside
/// TruckersMP, which bans for tools, or for a plugin whose sandbox hides that file from it.
pub(crate) fn relay_of(pid: u32, exe: &Path) -> Result<Option<Relay>, String> {
    if matches!(headstart_core::scs::plugin_in(pid).map_err(|e| e.to_string())?, headstart_core::scs::Plugin::Refused(_)) {
        return Ok(None);
    }
    let Some(dll) = process::loaded_backend(pid).map_err(|e| e.to_string())? else { return Ok(None) };
    #[cfg(target_os = "linux")]
    if headstart_core::scs::is_plugin(&dll) && headstart_core::sandbox::make_reachable(pid).is_err() {
        return Ok(None);
    }
    let file = game::path(&dll, exe).map_err(|e| e.to_string())?;
    let port = game::read_udp_port(&file).map_err(|e| e.to_string())?;
    Ok(port.map(|port| Relay { port, file, smoothing: None, vr_full_size: false, seated: false }))
}

#[tauri::command]
pub async fn list_games(app: AppHandle, state: State<'_, App>) -> Result<Vec<GameRow>, String> {
    state.ready()?;
    let known = KeptAtListing::of(&state);
    let mut rows = tauri::async_runtime::spawn_blocking(move || -> Result<Vec<GameRow>, String> {
        let backends = backends(&app)?;
        let catalog = app.state::<Packages>().catalog();
        let processes = process::list_windowed().map_err(|e| e.to_string())?;
        let state = app.state::<App>();
        let now = Instant::now();
        Ok(processes.into_iter().map(|p| row_for(&state.others, p, now, |p| game_row(&backends, catalog.as_deref(), &state.steam_ids, &|pid| state.started_without_anticheat(pid), p))).collect())
    })
    .await
    .map_err(|e| e.to_string())??;
    note_auto(&state, &known, &mut rows);
    follow_relays(&state, &known, &mut rows);
    state.status_tails.lock().retain(|pid, _| rows.iter().any(|r| r.process.pid == *pid));
    state.steam_ids.lock().retain(|pid, _| rows.iter().any(|r| r.process.pid == *pid));
    state.others.lock().retain(|pid, _| rows.iter().any(|r| r.process.pid == *pid));
    state.reconcile();
    // Last, so that what is kept about a program left out here is not forgotten.
    rows.retain(is_shown);
    Ok(rows)
}

#[derive(Serialize)]
pub struct GameStatus {
    loaded: bool,
    status: Option<Status>,
    log: PathBuf,
    /// Play starts this game with what 3D and VR work with.
    play_picks_renderer: bool,
    /// Why HeadStart leaves a game alone whose anti-cheat does not let it be read. It holds until
    /// the game closes.
    closed: Option<Msg>,
}

/// What `game_status` found for a game whose backend is loaded: the DLL loaded, the game's
/// exe, and how far the log has been read. A loaded backend cannot change while it stays loaded
/// (`any_loaded` refuses a second), so the next poll reads the game's modules only to see that
/// it still is, instead of probing the whole process again. The log path is looked up every
/// poll: a second copy of a game logs to its own file only once its backend has opened it.
pub struct StatusKept {
    dll: PathBuf,
    exe: PathBuf,
    tail: backend::StatusTail,
}

/// How long a failed read waits for the game to finish exiting. A game part way through closing
/// already fails reads (its modules, /proc/<pid>/exe) before the system counts it as ended.
const ENDING: Duration = Duration::from_millis(300);

/// A read of the game in `pid`, or None when it failed because the game has ended. A read of a
/// game that closes fails for a moment before the games list drops it, and that is no problem to
/// show the player: a page asking after the game is told it has ended instead.
pub(crate) async fn unless_ended<T>(pid: u32, read: Result<T, String>) -> Result<Option<T>, String> {
    let Err(e) = read else { return read.map(Some) };
    let waited = tauri::async_runtime::spawn_blocking(move || process::wait_exit(pid, ENDING))
        .await
        .map_err(|j| j.to_string())
        .and_then(|w| w.map_err(|w| w.to_string()));
    match waited {
        Ok(true) => Ok(None),
        Ok(false) => Err(e),
        Err(w) => Err(format!("{e} (whether the game has ended could not be read either: {w})")),
    }
}

/// The game's status, or None once the game has ended (`unless_ended`).
#[tauri::command]
pub async fn game_status(app: AppHandle, pid: u32) -> Result<Option<GameStatus>, String> {
    unless_ended(pid, read_status(&app, pid).await).await
}

async fn read_status(app: &AppHandle, pid: u32) -> Result<GameStatus, String> {
    let app = app.clone();
    app.state::<App>().ready()?;
    let kept = app.state::<App>().status_tails.lock().remove(&pid);
    tauri::async_runtime::spawn_blocking(move || -> Result<GameStatus, String> {
        // Whichever backend is in the game: the backends in use may no longer have it.
        let (found, closed) = match process::loaded_backend(pid) {
            Ok(found) => (found, None),
            // A game part way through closing refuses too, which `unless_ended` tells from the error.
            Err(e) if e.access_denied() => match crate::enable::closed_by_anticheat(&app, pid)? {
                Some(why) if !process::wait_exit(pid, ENDING).map_err(|w| w.to_string())? => (None, Some(why)),
                _ => return Err(e.to_string()),
            },
            Err(e) => return Err(e.to_string()),
        };
        let Some(found) = found else {
            let dll = match &kept {
                Some(k) => k.dll.clone(),
                None => backend_dll_for(&app, pid)?,
            };
            // A log left by an earlier run of the game says nothing about this one.
            let log = backend::log_path(&dll, &process::exe_path(pid).map_err(|e| e.to_string())?, pid).map_err(|e| e.to_string())?;
            return Ok(GameStatus { loaded: false, status: None, log, play_picks_renderer: false, closed });
        };
        let Read { status, log, play_picks_renderer } = read_on(&app.state::<App>(), pid, found, kept)?;
        Ok(GameStatus { loaded: true, status, log, play_picks_renderer, closed: None })
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Whether Play starts the game `exe` with what 3D and VR work with, by its profile beside the backend that is in it.
fn play_picks_renderer(dll: &Path, exe: &Path) -> Result<bool, String> {
    let (Some(folder), Some(name)) = (dll.parent(), exe.file_stem()) else { return Ok(false) };
    let name = format!("{}.toml", name.to_string_lossy());
    match std::fs::read_to_string(folder.join("profiles").join(&name)) {
        Ok(text) => Ok(cfg!(windows) && headstart_core::catalog::parse_profile(&name, &text)?.stereo_args.is_some()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(false),
        Err(e) => Err(format!("reading the profile {name}: {e}")),
    }
}

/// What a backend has logged.
pub struct Read {
    pub status: Option<backend::Status>,
    log: PathBuf,
    /// As in [`GameStatus`]. Only looked up for a game that draws with what 3D and VR do not work with.
    pub play_picks_renderer: bool,
}

#[cfg(test)]
impl Read {
    pub fn of(status: backend::Status, play_picks_renderer: bool) -> Read {
        Read { status: Some(status), log: PathBuf::new(), play_picks_renderer }
    }
}

/// What the backend `dll` in the game `pid` has logged, read on from what is `kept` of it.
fn read_on(state: &App, pid: u32, dll: PathBuf, kept: Option<StatusKept>) -> Result<Read, String> {
    let mut kept = match kept {
        Some(k) if k.dll == dll => k,
        _ => StatusKept { dll, exe: process::exe_path(pid).map_err(|e| e.to_string())?, tail: backend::StatusTail::default() },
    };
    let log = backend::log_path(&kept.dll, &kept.exe, pid).map_err(|e| e.to_string())?;
    let status = kept.tail.read(&log).map_err(|e| e.to_string())?;
    let refused = status.as_ref().is_some_and(|s| s.features.iter().any(|f| f.renderer.is_some()));
    let play_picks_renderer = refused && play_picks_renderer(&kept.dll, &kept.exe)?;
    state.status_tails.lock().insert(pid, kept);
    Ok(Read { status, log, play_picks_renderer })
}

/// What the backend in the game `pid` last said of itself, None while there is none in it.
#[cfg(windows)]
pub fn last_status(state: &App, pid: u32) -> Result<Option<Read>, String> {
    let Some(dll) = process::loaded_backend(pid).map_err(|e| e.to_string())? else { return Ok(None) };
    let kept = state.status_tails.lock().remove(&pid);
    read_on(state, pid, dll, kept).map(Some)
}

#[cfg(windows)]
/// Centres the window of each game Headstart has on, once, where the game opened it off centre
/// in its first two minutes (`window_place`). The first look comes within a second of the backend
/// going in.
pub fn centre_windows(app: &AppHandle, placer: &mut window_place::Placer) {
    let games: Vec<u32> = app.state::<App>().relays.lock().keys().copied().collect();
    for r in placer.step(&games) {
        match r {
            Ok(window_place::Placed::Moved { pid, from, to }) => {
                crate::applog::settled(&format!("centre {pid}"));
                crate::applog::line(&format!("centred process {pid}'s window: {from:?} to {to:?}"));
            }
            Ok(window_place::Placed::Left { pid, why }) => {
                crate::applog::settled(&format!("centre {pid}"));
                crate::applog::line(&format!("left process {pid}'s window where it is: {why}"));
            }
            // Logged once while it says the same.
            Err((pid, e)) => crate::applog::line_when_changed(&format!("centre {pid}"), &format!("could not centre process {pid}'s window: {e}")),
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    #[cfg(windows)]
    #[test]
    fn a_package_draws_for_vr_once_it_has_said_so() {
        let said = |features: &[(&str, Option<&str>)]| {
            let mut status = backend::Status::default();
            status.features = features.iter().map(|(name, off)| backend::Feature { name: name.to_string(), off: off.map(Into::into), why: None, renderer: None, failed: false }).collect();
            draws_for_vr(&status)
        };
        assert!(said(&[("head", None), ("vr", None)]));
        assert!(!said(&[("vr", Some("the game runs on its software renderer"))]));
        assert!(!said(&[("head", None), ("stereo", None)]), "a version of it from before VR");
    }

    #[test]
    fn the_profile_beside_the_backend_says_whether_play_picks_the_renderer() {
        let dir = std::env::temp_dir().join(format!("headstart-picks-renderer-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("profiles")).unwrap();
        let profile = |name: &str, more: &str| std::fs::write(dir.join("profiles").join(format!("{name}.toml")), format!("[game]\nname = \"A\"\nexe = \"{name}.exe\"\nsteam = 5\n{more}")).unwrap();
        profile("A.B", "stereo_args = [\"-x\"]\n");
        profile("C", "");
        let picks = |exe: &str| play_picks_renderer(&dir.join("backend.dll"), Path::new(exe)).unwrap();
        assert_eq!((picks("A.B.exe"), picks("C.exe"), picks("D.exe")), (cfg!(windows), false, false));
        std::fs::remove_dir_all(&dir).unwrap();
    }
    use crate::testing::auto_app;

    #[test]
    fn a_game_that_has_exited_has_ended_and_a_running_one_has_not() {
        let read = |pid| tauri::async_runtime::block_on(unless_ended::<()>(pid, Err("the read failed".into())));
        assert_eq!(read(std::process::id()), Err("the read failed".into()));
        assert_eq!(tauri::async_runtime::block_on(unless_ended(std::process::id(), Ok(7))), Ok(Some(7)));
        let mut child = std::process::Command::new(std::env::current_exe().unwrap())
            .arg("--list")
            .stdout(std::process::Stdio::null())
            .spawn()
            .unwrap();
        let pid = child.id();
        child.wait().unwrap();
        assert_eq!(read(pid), Ok(None));
    }

    /// A game with anti-cheat that HeadStart may not load into.
    pub(crate) fn held_row(pid: u32) -> GameRow {
        GameRow { unjudged: true, ..row(pid, true) }
    }

    fn row(pid: u32, backend_loaded: bool) -> GameRow {
        GameRow {
            process: process::WindowedProcess { pid, name: "Game.exe".into(), title: "Game".into(), exe_path: None, window_unseen: false },
            engine: None,
            info: None,
            probe_error: None,
            backend_loaded,
            auto_note: None,
            installed_mod: None,
            parked: None,
            java_main: None,
            product_name: None,
            files: Vec::new(),
            steam: None,
            package: None,
            dll: None,
            unjudged: false,
        }
    }

    #[test]
    fn a_program_that_is_no_game_is_looked_at_every_15_s_once_it_has_settled() {
        let others = Others::default();
        let start = Instant::now();
        let looked = |secs: u64, exe: &str, title: &str, found: GameRow| {
            let mut looked = false;
            let p = process::WindowedProcess { pid: 1, name: "a".into(), title: title.into(), exe_path: Some(exe.into()), window_unseen: false };
            let got = row_for(&others, p, start + Duration::from_secs(secs), |p| {
                looked = true;
                GameRow { process: p, ..found }
            });
            assert_eq!(got.process.title, title);
            looked
        };
        assert!(looked(0, "a.exe", "A", row(1, false)));
        assert!(looked(3, "a.exe", "A", row(1, false)), "its engine may still be loading");
        assert!(looked(31, "a.exe", "A", row(1, false)));
        assert!(!looked(33, "a.exe", "A, a new title", row(1, false)));
        assert!(looked(46, "a.exe", "A", row(1, false)));
        assert!(looked(48, "b.exe", "B", row(1, false)), "another program has the process id");
        let game = || GameRow { dll: Some(PathBuf::from("x.dll")), ..row(1, false) };
        assert!(looked(100, "b.exe", "B", game()));
        assert!(looked(101, "b.exe", "B", game()), "a game is looked at every time");
        let unread = || GameRow { probe_error: Some("locked".into()), ..row(1, false) };
        assert!(looked(102, "b.exe", "B", unread()));
        assert!(looked(103, "b.exe", "B", unread()), "so is one that did not read");
    }

    #[test]
    fn a_program_with_no_window_is_shown_only_when_it_is_or_may_be_a_supported_game() {
        let info = |supported| EngineInfo { engine: headstart_core::engine::GameEngine::Unknown, label: String::new(), supported, backend: String::new(), profile: None, plugin: None, stereo: false, packaged: false, vr_full_size: false };
        let unseen = |supported| {
            let mut r = row(1, false);
            r.process.window_unseen = true;
            r.info = Some(info(supported));
            r
        };
        assert!(is_shown(&unseen(true)));
        assert!(!is_shown(&unseen(false)));
        assert!(is_shown(&GameRow { backend_loaded: true, ..unseen(false) }));
        assert!(is_shown(&GameRow { probe_error: Some("denied".into()), ..unseen(false) }));
        assert!(is_shown(&GameRow { info: Some(info(false)), ..row(1, false) }), "a program with a window");
    }

    #[test]
    fn auto_mode_s_notes_reach_the_rows_and_go_with_the_processes_that_closed() {
        let app = auto_app();
        app.auto_done.lock().insert(1, Some("Turned on by Auto head tracking".into()));
        app.auto_done.lock().insert(2, None);
        app.auto_done.lock().insert(9, Some("Auto head tracking could not turn it on".into()));
        app.auto_ignored.lock().insert(2, std::time::Instant::now());
        app.auto_ignored.lock().insert(9, std::time::Instant::now());
        let mut rows = vec![row(1, true), row(2, false), row(3, false)];
        note_auto(&app, &KeptAtListing::of(&app), &mut rows);
        let notes: Vec<Option<String>> = rows.iter().map(|r| r.auto_note.as_ref().map(Msg::to_string)).collect();
        assert_eq!(notes, [Some("Turned on by Auto head tracking".to_string()), None, None]);
        assert_eq!(app.auto_done.lock().keys().copied().collect::<Vec<u32>>(), [1, 2]);
        assert_eq!(app.auto_ignored.lock().keys().copied().collect::<Vec<u32>>(), [2]);
    }

    #[test]
    fn a_relay_goes_with_a_game_that_closed_or_lost_the_backend() {
        let app = auto_app();
        for pid in [1, 2, 3] {
            app.relays.lock().insert(pid, Relay { port: 5000, file: PathBuf::from("x.ini"), smoothing: None, vr_full_size: false, seated: false });
        }
        follow_relays(&app, &KeptAtListing::of(&app), &mut [row(1, true), row(2, false)]);
        assert_eq!(app.relays.lock().keys().copied().collect::<Vec<u32>>(), [1]);
    }

    #[test]
    fn a_game_known_to_keep_the_headsets_size_only_after_its_relay_was_made_does_keep_it() {
        let app = auto_app();
        let mut packaged = row(1, true);
        packaged.info = Some(EngineInfo { engine: headstart_core::engine::GameEngine::Unknown, label: String::new(), supported: true, backend: String::new(), profile: None, plugin: None, stereo: false, packaged: true, vr_full_size: true });
        app.relays.lock().insert(1, Relay { port: 5000, file: PathBuf::from("x.ini"), smoothing: None, vr_full_size: false, seated: false });
        for rows in [&mut [packaged], &mut [row(1, true)]] {
            follow_relays(&app, &KeptAtListing::of(&app), rows);
            assert!(app.relays.lock()[&1].vr_full_size);
        }
    }

    #[test]
    fn a_game_known_to_be_played_from_a_seat_only_after_its_relay_was_made_is_seated() {
        let app = auto_app();
        let mut driven = row(1, true);
        let profile = Profiled::Named { game: "A".into(), path: PathBuf::new(), refused_anticheat: None, manual_anticheat: None, starts_without_anticheat: false, seated: true, prerelease: None, online_warning: None };
        driven.info = Some(EngineInfo { engine: headstart_core::engine::GameEngine::Unknown, label: String::new(), supported: true, backend: String::new(), profile: Some(profile), plugin: None, stereo: false, packaged: false, vr_full_size: false });
        app.relays.lock().insert(1, Relay { port: 5000, file: PathBuf::from("x.ini"), smoothing: None, vr_full_size: false, seated: false });
        for rows in [&mut [driven], &mut [row(1, true)]] {
            follow_relays(&app, &KeptAtListing::of(&app), rows);
            assert!(app.relays.lock()[&1].seated);
        }
    }

    #[test]
    fn a_game_whose_relay_cannot_be_read_keeps_its_row_with_why_and_the_list_goes_on() {
        let app = auto_app();
        let mut gone = row(0xFFFF_FFF0, true);
        gone.dll = Some(PathBuf::from(r"C:\b\unreal\UniversalHeadTracking.Unreal.dll"));
        gone.process.exe_path = Some(r"D:\Games\X\x.exe".into());
        let mut rows = [gone, row(2, false)];
        follow_relays(&app, &KeptAtListing::of(&app), &mut rows);
        assert!(rows[0].probe_error.as_ref().is_some_and(|e| e.key == "error.no_relay" && e.detail.is_some()));
        assert_eq!(rows[1].probe_error, None);
        assert!(app.relays.lock().is_empty());
    }

    #[test]
    fn what_came_while_the_games_were_being_listed_is_kept_whatever_the_list_says() {
        let app = auto_app();
        let known = KeptAtListing::of(&app);
        app.relays.lock().insert(2, Relay { port: 5000, file: PathBuf::from("x.ini"), smoothing: None, vr_full_size: false, seated: false });
        app.auto_done.lock().insert(9, Some("Turned on by Auto head tracking".into()));
        app.auto_ignored.lock().insert(9, std::time::Instant::now());
        let mut rows = vec![row(2, false)];
        note_auto(&app, &known, &mut rows);
        follow_relays(&app, &known, &mut rows);
        assert_eq!(app.relays.lock().keys().copied().collect::<Vec<u32>>(), [2]);
        assert_eq!(app.auto_done.lock().keys().copied().collect::<Vec<u32>>(), [9]);
        assert_eq!(app.auto_ignored.lock().keys().copied().collect::<Vec<u32>>(), [9]);
    }
}
