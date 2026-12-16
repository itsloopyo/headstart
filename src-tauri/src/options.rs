// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The settings a game's backend reads: Defaults.ini, and the options file of a running game
//! or of a game the catalog lists, before it runs.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use headstart_core::catalog;
use headstart_core::engine::{self, GameEngine};
use headstart_core::prefs::defaults_file::{self, DefaultsReport, DefaultsState, Done, RowEdit};
use headstart_core::prefs::game::{self, GameEdit, GameOptions, GameReport, GameSource};
use headstart_core::prefs::profile;
use headstart_core::profiled::Profiled;
use headstart_core::stores::{self, Launch};
use headstart_core::{game_files, inject, process};
use parking_lot::Mutex;
use tauri::{AppHandle, Manager, State};

use crate::games::{backend_of, backends};
use crate::App;

/// Defaults.ini, which every backend reads: `%AppData%\CameraUnlock\Defaults.ini`.
pub fn defaults_ini() -> Result<PathBuf, String> {
    let config = dirs::config_dir().ok_or("Windows reported no roaming AppData folder, so HeadStart cannot find Defaults.ini")?;
    Ok(config.join("CameraUnlock").join("Defaults.ini"))
}

#[tauri::command]
pub async fn defaults_state(state: State<'_, App>) -> Result<DefaultsState, String> {
    state.ready()?;
    let path = defaults_ini()?;
    tauri::async_runtime::spawn_blocking(move || defaults_file::state(&path)).await.map_err(|e| e.to_string())
}

#[tauri::command]
pub async fn defaults_set_rows(state: State<'_, App>, expected: Option<String>, edits: Vec<RowEdit>) -> Result<DefaultsReport, String> {
    state.ready()?;
    let path = defaults_ini()?;
    tauri::async_runtime::spawn_blocking(move || defaults_file::set_rows(&path, expected.as_deref(), &edits))
        .await
        .map_err(|e| e.to_string())
}

/// A game's options file, Defaults.ini, and the profile its backend picks.
struct GameFiles {
    path: PathBuf,
    defaults_ini: PathBuf,
    profile: Option<(String, profile::GameDefaults)>,
    backend: String,
    engine: GameEngine,
}

impl GameFiles {
    fn source(&self) -> GameSource<'_> {
        GameSource { path: &self.path, defaults_ini: &self.defaults_ini, profile: self.profile.clone(), backend: &self.backend, engine: self.engine }
    }
}

/// The profile at `path` as shown to the player, and the option values it gives the game.
fn profile_defaults(backend: &str, path: &Path) -> Result<(String, profile::GameDefaults), String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("reading {}: {e}", path.display()))?;
    let shown = path.display().to_string();
    let defaults = profile::game_defaults(backend, &shown, &text).map_err(|e| e.to_string())?;
    Ok((shown, defaults))
}

fn game_files(app: &AppHandle, pid: u32) -> Result<GameFiles, String> {
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let backends = backends(app)?;
    let catalog = app.state::<crate::packages::Packages>().catalog();
    let (id, package) = backends.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    let dll = id.dll.ok_or_else(|| format!("HeadStart has no backend for {}", id.info.label))?;
    let backend = backend_of(&backends, &dll);
    let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
    if let Some(entry) = package {
        let place = game_files::Place::for_dll(&dll, game_files::Known::for_game(pid).map_err(|e| e.to_string())?).map_err(|e| e.to_string())?;
        let folder = place.package_data(&exe).map_err(|e| e.to_string())?;
        return Err(format!("{} keeps its own settings, in {}", entry.name, folder.display()));
    }
    let profile = match id.info.profile {
        Some(Profiled::Named { path, .. }) => Some(profile_defaults(&backend.name, &path)?),
        Some(Profiled::Pending { reason }) => return Err(reason.to_string()),
        Some(Profiled::Untested) => None,
        None => unreachable!("a game a backend loads into has been through its profiles"),
    };
    let loaded = inject::loaded_dll(pid, &dll).map_err(|e| e.to_string())?;
    Ok(GameFiles {
        path: game::path(&loaded, &exe).map_err(|e| e.to_string())?,
        defaults_ini: defaults_ini()?,
        profile,
        backend: backend.name.clone(),
        engine: id.engine.engine,
    })
}

/// The game's options, or None once the game has ended (`games::unless_ended`).
#[tauri::command]
pub async fn game_options(app: AppHandle, pid: u32) -> Result<Option<GameOptions>, String> {
    app.state::<App>().ready()?;
    let read = tauri::async_runtime::spawn_blocking(move || {
        let files = game_files(&app, pid)?;
        game::options(&files.source()).map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?;
    crate::games::unless_ended(pid, read).await
}

#[tauri::command]
pub async fn game_set_rows(app: AppHandle, pid: u32, expected: Option<String>, edits: Vec<GameEdit>) -> Result<GameReport, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let files = game_files(&app, pid)?;
        game::set_rows(&files.source(), expected.as_deref(), &edits).map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The settings files of a game the catalog lists, `key` as "<backend>/<game name>", for
/// before it runs: one for each executable its profile names, as the backend names the file
/// of the process it loads into, the profile's own `exe` first. Each carries `engine`.
fn catalog_game_files(app: &AppHandle, key: &str, engine: GameEngine) -> Result<Vec<GameFiles>, String> {
    let (backend, profiled) = catalog_profile(app, key)?;
    if profiled.exes.is_empty() {
        let by = if profiled.java_mains.is_empty() { "the mod folder it runs from" } else { "the Java program it runs" };
        return Err(format!(
            "HeadStart tells {} apart by {by}, not by its executable, so it knows the game's settings file only once it runs. Start it, then change its settings on its page under Running games",
            profiled.name
        ));
    }
    if let Some(pattern) = profiled.exes.iter().find(|e| e.contains(['*', '?'])) {
        return Err(format!(
            "{} names its executable by the pattern {pattern}, so HeadStart knows the game's settings file only once it runs. Start it, then change its settings on its page under Running games",
            profiled.path.display()
        ));
    }
    let dll = backend.dll.as_ref().or(backend.dll_x86.as_ref()).expect("a backend has a 64-bit or a 32-bit DLL");
    let (shown, defaults) = profile_defaults(&backend.name, &profiled.path)?;
    let defaults_ini = defaults_ini()?;
    profiled
        .exes
        .iter()
        .map(|exe| {
            Ok(GameFiles {
                path: game::path(dll, Path::new(exe)).map_err(|e| e.to_string())?,
                defaults_ini: defaults_ini.clone(),
                profile: Some((shown.clone(), defaults.clone())),
                backend: backend.name.clone(),
                engine,
            })
        })
        .collect()
}

fn catalog_profile(app: &AppHandle, key: &str) -> Result<(headstart_core::manifest::Backend, catalog::CatalogGame), String> {
    backends(app)?
        .list
        .iter()
        .find_map(|b| b.profiles.iter().find(|g| format!("{}/{}", b.name, g.name) == key).map(|g| (b.clone(), g.clone())))
        .ok_or_else(|| format!("No profile is called {key}"))
}

/// What a game of the unreal backend says of GameFov before it runs when the engine of its
/// install cannot be read: UE3 and later games share the backend and only UE3 keeps its own.
const ENGINE_UNKNOWN: &str = "HeadStart tells an Unreal Engine 3 game, whose field of view it cannot change yet, from a later one by the game's installed files, and it found none of this game's executables in a folder a store gives. Its page under Running games says once it runs.";

/// The engine Headstart reads a catalog game's install as, for the one backend where it changes
/// what the game's file means (game_fov::own_only), worked out once per game while Headstart
/// runs: a walk of the install folder is too slow for each step of a dragged slider. `None`
/// when no store gives an install folder holding one of its executables.
fn catalog_engine(app: &AppHandle, key: &str) -> Result<Option<GameEngine>, String> {
    static KNOWN: std::sync::OnceLock<Mutex<BTreeMap<String, Option<GameEngine>>>> = std::sync::OnceLock::new();
    let known = KNOWN.get_or_init(Default::default);
    if let Some(engine) = known.lock().get(key) {
        return Ok(*engine);
    }
    let (backend, profiled) = catalog_profile(app, key)?;
    let engine = if backend.name == "unreal" { installed_engine(&profiled)? } else { Some(GameEngine::Unknown) };
    // Not found is asked again, so installing the game while Headstart runs is seen.
    if engine.is_some() {
        known.lock().insert(key.to_string(), engine);
    }
    Ok(engine)
}

/// The engine read from the first of the game's executables found within four folders of the
/// install folder a store gives, as for a running game. `None` when no store gives a folder,
/// a store whose install Headstart cannot start included, or none of its executables is there.
fn installed_engine(profiled: &catalog::CatalogGame) -> Result<Option<GameEngine>, String> {
    let Some(Launch { root: Some(root), .. }) = stores::scan().find(&profiled.stores)? else { return Ok(None) };
    fn find(dir: &Path, names: &[String], depth: u32) -> Result<Option<PathBuf>, String> {
        let mut dirs = Vec::new();
        for e in std::fs::read_dir(dir).map_err(|e| format!("reading {}: {e}", dir.display()))? {
            let e = e.map_err(|e| format!("reading {}: {e}", dir.display()))?;
            let kind = e.file_type().map_err(|err| format!("reading {}: {err}", e.path().display()))?;
            if kind.is_file() && names.iter().any(|n| n.eq_ignore_ascii_case(&e.file_name().to_string_lossy())) {
                return Ok(Some(e.path()));
            }
            if kind.is_dir() {
                dirs.push(e.path());
            }
        }
        if depth > 0 {
            for d in dirs {
                if let Some(found) = find(&d, names, depth - 1)? {
                    return Ok(Some(found));
                }
            }
        }
        Ok(None)
    }
    match find(&root, &profiled.exes, 4)? {
        Some(exe) => Ok(Some(engine::identify(&process::probe_file(&exe).map_err(|e| e.to_string())?).engine)),
        None => Ok(None),
    }
}

/// Why Headstart does not edit a game with several executables here: their files hold different
/// values for a row, and one view cannot show both. A row a file leaves to its fallback, by
/// `default` or no line, counts as the same in each.
fn files_differ(files: &[GameFiles], shown: &GameOptions) -> Result<Option<String>, String> {
    let held = |o: &GameOptions| -> Vec<Option<String>> {
        o.rows
            .iter()
            .map(|r| match &r.held {
                game::Held::Missing | game::Held::Default => None,
                game::Held::Set { text } | game::Held::Invalid { text, .. } => Some(text.clone()),
            })
            .collect()
    };
    for other in &files[1..] {
        if held(&game::options(&other.source()).map_err(|e| e.to_string())?) != held(shown) {
            return Ok(Some(format!(
                "This game has a settings file for each of its executables, and {} and {} hold different settings, so HeadStart does not change them here. Change them on its page under Running games while the one you play runs.",
                files[0].path.display(),
                other.path.display()
            )));
        }
    }
    Ok(None)
}

fn catalog_options(app: &AppHandle, key: &str) -> Result<(Vec<GameFiles>, GameOptions), String> {
    let engine = catalog_engine(app, key)?;
    let files = catalog_game_files(app, key, engine.unwrap_or(GameEngine::Unknown))?;
    let mut options = game::options(&files[0].source()).map_err(|e| e.to_string())?;
    if engine.is_none() {
        options.game_fov_own_only = Some(ENGINE_UNKNOWN.to_string());
    }
    if options.not_edited.is_none() {
        options.not_edited = files_differ(&files, &options)?;
    }
    Ok((files, options))
}

#[tauri::command]
pub async fn catalog_game_options(app: AppHandle, key: String) -> Result<GameOptions, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || catalog_options(&app, &key).map(|(_, options)| options))
        .await
        .map_err(|e| e.to_string())?
}

/// Writes the edits to the file `catalog_game_options` shows, checked against `expected`, then
/// to the file of each other executable the profile names, so the game runs with them
/// whichever one starts. Nothing is written while the files differ, and a file after the
/// first that is not written stops the rest with its reason.
#[tauri::command]
pub async fn catalog_game_set_rows(app: AppHandle, key: String, expected: Option<String>, edits: Vec<GameEdit>) -> Result<GameReport, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let (files, before) = catalog_options(&app, &key)?;
        if let Some(why) = before.not_edited.filter(|_| files.len() > 1) {
            return Err(why);
        }
        let (shown, others) = files.split_first().expect("a game with executables has a file for each");
        for other in others {
            if let Some(why) = game::options(&other.source()).map_err(|e| e.to_string())?.not_edited {
                return Err(format!("HeadStart does not change {}, the settings file of the game's other executable: {why}", other.path.display()));
            }
        }
        let mut report = game::set_rows(&shown.source(), expected.as_deref(), &edits).map_err(|e| e.to_string())?;
        report.options.game_fov_own_only = before.game_fov_own_only;
        if !matches!(report.outcome, Done::Written) {
            return Ok(report);
        }
        for other in others {
            let now = game::options(&other.source()).map_err(|e| e.to_string())?.identity;
            let written = game::set_rows(&other.source(), now.as_deref(), &edits).map_err(|e| e.to_string())?;
            let why = match written.outcome {
                Done::Written => continue,
                Done::Changed { message } | Done::Refused { message } | Done::Failed { message } => message,
            };
            return Err(format!(
                "HeadStart wrote {} but not {}, the settings file of the game's other executable: {why}",
                shown.path.display(),
                other.path.display()
            ));
        }
        Ok(report)
    })
    .await
    .map_err(|e| e.to_string())?
}
