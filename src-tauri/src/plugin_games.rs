// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The games that load HeadStart's plugin themselves (`headstart_core::scs`). HeadStart loads
//! nothing into them: the player sets the game up once while it is closed, and from then on the
//! tracker is passed on to the plugin in every run of it.

use std::collections::BTreeSet;
use std::path::{Path, PathBuf};
use std::time::Duration;

use headstart_core::locale::Msg;
use headstart_core::prefs::game;
use headstart_core::scs::{self, Place};
use headstart_core::{game_files, msg, process, stores};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::games::backends;
use crate::launch::catalog_game;
use crate::relays::{Load, ENABLING};
use crate::tracker::PLAYERS;
use crate::{applog, App, PRERELEASE_SHOWN};

/// The first of the ports the plugin in `game` listens on, one for each player's relay. The game
/// starts without HeadStart choosing a port for it, so each has its own, past those the other
/// games are given (relays.rs's GAME_PORTS).
fn port(game: &scs::Game) -> u16 {
    const FIRST: u16 = 49136;
    let at = scs::GAMES.iter().position(|g| g == game).expect("the game is one of GAMES");
    FIRST + (at * PLAYERS) as u16
}

/// One installed game that takes the plugin.
struct Installed {
    name: String,
    game: &'static scs::Game,
    place: Place,
    dll: PathBuf,
}

/// The plugin backend's DLL, where this HeadStart has it.
fn plugin_dll(app: &AppHandle) -> Result<Option<PathBuf>, String> {
    Ok(backends(app)?.list.iter().find(|b| b.name == scs::BACKEND).and_then(|b| b.dll.clone()))
}

fn is_plugin(key: &str) -> bool {
    key.split_once('/').is_some_and(|(backend, _)| backend == scs::BACKEND)
}

/// The installed game the Games page calls `key`; None when no store has it installed.
fn installed(app: &AppHandle, key: &str) -> Result<Option<Installed>, Msg> {
    if !cfg!(windows) {
        return Err(msg!("plugin.windows_only"));
    }
    let game = catalog_game(app, key)?;
    if let (Some(why), false) = (&game.prerelease, PRERELEASE_SHOWN) {
        return Err(headstart_core::profiled::parked_note(why));
    }
    let takes = game.exes.iter().find_map(|e| scs::game_of(e)).ok_or_else(|| format!("{} is not a game that takes the plugin", game.name))?;
    let Some(root) = stores::scan().find(&game.stores)?.and_then(|l| l.root) else { return Ok(None) };
    let documents = dirs::document_dir().ok_or("Windows gave no Documents folder")?;
    let dll = plugin_dll(app)?.ok_or("this HeadStart has no plugin for the game")?;
    Ok(Some(Installed { name: game.name, game: takes, place: Place::new(&root, takes, &documents), dll }))
}

fn is_running(game: &scs::Game) -> Result<bool, Msg> {
    Ok(scs::running().map_err(|e| e.to_string())?.iter().any(|(_, g)| *g == game))
}

/// Sets the game up. The game must be closed.
fn set_up(app: &AppHandle, i: &Installed) -> Result<scs::Done, Msg> {
    while_closed(app, i, || put_in(app, i))
}

/// Brings a game that is set up in line with this HeadStart. Whether it is set up is asked with
/// the lock held, so a Remove just before is not undone.
fn bring_up_to_date(app: &AppHandle, i: &Installed) -> Result<(), Msg> {
    while_closed(app, i, || {
        if i.place.is_set_up(&i.dll)? {
            put_in(app, i)?;
        }
        Ok(())
    })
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
    /// The game profiles set up just now, after Set up.
    profiles: Option<usize>,
    /// The controls files HeadStart could not add itself to.
    skipped: Vec<String>,
}

/// None for a game that takes no plugin, or that no store has installed.
fn state(app: &AppHandle, key: &str) -> Result<Option<State>, Msg> {
    if !is_plugin(key) {
        return Ok(None);
    }
    let Some(i) = installed(app, key)? else { return Ok(None) };
    let set_up = i.place.is_set_up(&i.dll)?;
    let skipped = if set_up { i.place.not_understood()?.iter().map(|f| f.display().to_string()).collect() } else { Vec::new() };
    Ok(Some(State { set_up, profiles: None, skipped }))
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

#[tauri::command]
pub async fn plugin_set_up(app: AppHandle, key: String) -> Result<State, Msg> {
    blocking(app, move |app| {
        let i = required(app, &key)?;
        let done = set_up(app, &i)?;
        applog::line(&format!("plugin: {} is set up, with {} game profiles", i.name, done.profiles));
        let skipped = done.skipped.iter().map(|(f, _)| f.display().to_string()).collect();
        Ok(State { set_up: true, profiles: Some(done.profiles), skipped })
    })
    .await
}

#[tauri::command]
pub async fn plugin_take_out(app: AppHandle, key: String) -> Result<State, Msg> {
    blocking(app, move |app| {
        let i = required(app, &key)?;
        while_closed(app, &i, || i.place.take_out(&i.dll))?;
        applog::line(&format!("plugin: taken out of {}", i.name));
        Ok(State { set_up: false, profiles: None, skipped: Vec::new() })
    })
    .await
}

/// Play's start of a game that takes the plugin: refused until the game is set up, and with the
/// plugin and the game profiles brought up to date first.
pub fn before_play(app: &AppHandle, key: &str) -> Result<(), Msg> {
    if !is_plugin(key) {
        return Ok(());
    }
    let i = required(app, key)?;
    if !i.place.is_set_up(&i.dll)? {
        return Err(msg!("plugin.needed", game = &i.name));
    }
    // Play of a game already running brings its window up.
    if !is_running(i.game)? {
        bring_up_to_date(app, &i)?;
    }
    Ok(())
}

/// Brings each game the player set up in line with this HeadStart while it is closed: a newer
/// plugin, and a game profile made, or controls reset, since. What fails is in HeadStart's log,
/// and Play says it.
pub fn keep_up(app: &AppHandle) {
    if !cfg!(windows) {
        return;
    }
    let listed = match backends(app) {
        Ok(b) => b,
        Err(e) => return applog::line_when_changed("plugin keep up", &format!("plugin: the backends could not be read: {e}")),
    };
    let Some(backend) = listed.list.iter().find(|b| b.name == scs::BACKEND) else { return };
    for g in backend.profiles.iter().filter(|g| g.prerelease.is_none() || PRERELEASE_SHOWN) {
        let key = format!("{}/{}", scs::BACKEND, g.name);
        let kept = installed(app, &key).and_then(|i| {
            let Some(i) = i else { return Ok(()) };
            if i.place.is_set_up(&i.dll)? && !is_running(i.game)? {
                bring_up_to_date(app, &i)?;
            }
            Ok(())
        });
        if let Err(e) = kept {
            applog::line_when_changed(&format!("plugin keep up {key}"), &format!("plugin: {} could not be brought up to date: {e}", g.name));
        }
    }
}

/// Brings the games up to date as HeadStart starts, off its start. The stores' records are read
/// behind the window coming up.
pub fn start(app: &AppHandle) -> std::io::Result<()> {
    keep_up_soon(app, Duration::from_secs(5))
}

fn keep_up_soon(app: &AppHandle, after: Duration) -> std::io::Result<()> {
    let app = app.clone();
    std::thread::Builder::new().name("plugin-games".into()).spawn(move || {
        std::thread::sleep(after);
        keep_up(&app);
    })?;
    Ok(())
}

/// For a game that loads the backend at `dll` itself: On once the plugin is in it, Waiting while
/// the game has still to load it, and why not when the game is not set up. None for the others,
/// which HeadStart loads into. Where the game stands is on its page too.
pub fn join(app: &AppHandle, dll: &Path, pid: u32) -> Result<Option<Load>, Msg> {
    if plugin_dll(app)?.as_deref() != Some(dll) {
        return Ok(None);
    }
    let stands = stand(app, dll, pid);
    let note = match &stands {
        Ok(Load::On(_)) => msg!("auto.on"),
        Ok(Load::Waiting(why)) | Err(why) => why.clone(),
    };
    app.state::<App>().auto_done.lock().insert(pid, Some(note));
    stands.map(Some)
}

fn stand(app: &AppHandle, dll: &Path, pid: u32) -> Result<Load, Msg> {
    if !cfg!(windows) {
        return Err(msg!("plugin.windows_only"));
    }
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
    if plugin == scs::Plugin::In {
        let relay = crate::games::relay_of(pid, &exe)?.ok_or_else(|| format!("the settings file of {} gives no port", exe.display()))?;
        let port = relay.port;
        state.relays.lock().insert(pid, relay);
        state.reconcile();
        applog::line(&format!("plugin: passing the tracker on to process {pid} on port {port}"));
        return Ok(Load::On(port));
    }
    if scs::is_beside(&exe, dll)? {
        return Ok(Load::Waiting(msg!("plugin.waiting")));
    }
    let game = exe.file_name().and_then(|n| scs::game_of(&n.to_string_lossy())).map_or_else(|| exe.display().to_string(), |g| g.name().to_string());
    Err(msg!("plugin.needed", game = game))
}

/// Joins each running game that has loaded the plugin, and puts on the page of one that has not
/// where it stands, whether or not Auto inject is on: setting the game up is what turned head
/// tracking on in it. Once one of them has closed, brings the games up to date.
pub fn join_running(app: &AppHandle) {
    if !cfg!(windows) {
        return;
    }
    static RUNNING: Mutex<BTreeSet<u32>> = Mutex::new(BTreeSet::new());
    let joined = || -> Result<(), Msg> {
        let Some(dll) = plugin_dll(app)? else { return Ok(()) };
        let now: BTreeSet<u32> = scs::running().map_err(|e| e.to_string())?.into_iter().map(|(pid, _)| pid).collect();
        let before = std::mem::replace(&mut *RUNNING.lock(), now.clone());
        if !before.is_subset(&now) {
            keep_up_soon(app, Duration::ZERO).map_err(|e| format!("no thread to bring the games up to date on: {e}"))?;
        }
        for pid in now {
            // These two hold until the game closes: it reads its plugins only as it starts.
            let settled = app.state::<App>().auto_done.lock().get(&pid).is_some_and(|n| {
                n.as_ref().is_some_and(|n| matches!(n.key, "plugin.needed" | "guard.refused.truckersmp"))
            });
            if !settled {
                // Why it did not go on is on the game's page.
                let _ = join(app, &dll, pid);
            }
        }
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
    fn each_plugin_game_has_ports_of_its_own_past_the_other_games() {
        let mut next = 49136;
        for g in scs::GAMES {
            assert_eq!(port(g), next, "{}", g.exe);
            next += PLAYERS as u16;
        }
        assert!(next <= 49152, "Windows gives ports from 49152 to any program that asks");
    }

    #[test]
    fn only_the_plugin_backend_s_games_take_the_plugin() {
        assert!(is_plugin("prism3d/Euro Truck Simulator 2"));
        assert!(!is_plugin("unreal/Prism3d"));
        assert!(!is_plugin("prism3d"));
    }
}
