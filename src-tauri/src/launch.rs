// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Play: the games the stores have installed, the start of one, and the watch that turns
//! head tracking on in it once it comes up (`play`). A game whose profile names how it starts
//! from its own executable around its launcher is started that way; one started without its
//! anti-cheat is looked at again for as long as it runs.

use std::collections::BTreeMap;
use std::time::{Duration, Instant};

use headstart_core::catalog::{self, CatalogBackend, CatalogGame};
use headstart_core::locale::{Arg, Msg};
use headstart_core::manifest::Backends;
use headstart_core::profiled::Profiled;
use headstart_core::stores::{self, Launch};
use headstart_core::{guard, msg, process};
use serde::Serialize;
use tauri::{AppHandle, Manager, State};

use crate::enable::enable_by_hand;
use crate::games::backends;
use crate::{packages, play, plugin_games, App, PRERELEASE_SHOWN};

#[tauri::command]
pub async fn supported_games(app: AppHandle) -> Result<Vec<CatalogBackend>, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || listed(&app).map(|c| shown_catalog(c, PRERELEASE_SHOWN)))
        .await
        .map_err(|e| e.to_string())?
}

/// Every game a backend's profile names, and every game the catalog has a package for. A
/// development build lists a package's dev build as a game of its own, which only the Games
/// page and Play's start from it ever name: a running process is told by `identify_packaged`,
/// which knows the game and never its dev build.
pub fn listed(app: &AppHandle) -> Result<Vec<CatalogBackend>, String> {
    let mut listed = catalog::catalog(&*backends(app)?);
    if let Some(packages) = app.state::<packages::Packages>().catalog() {
        packages::add_games(&packages, &mut listed, PRERELEASE_SHOWN);
    }
    Ok(listed)
}

/// The game the Games page names by "<backend>/<game name>".
pub fn catalog_game(app: &AppHandle, key: &str) -> Result<CatalogGame, String> {
    listed(app)?
        .into_iter()
        .flat_map(|b| b.games.into_iter().map(move |g| (format!("{}/{}", b.name, g.name), g)))
        .find(|(k, _)| k == key)
        .map(|(_, g)| g)
        .ok_or_else(|| format!("No profile is called {key}"))
}

/// The catalog the Games page lists: a build that parks pre-release games lists none of them
/// as supported.
pub fn shown_catalog(mut catalog: Vec<CatalogBackend>, prerelease_shown: bool) -> Vec<CatalogBackend> {
    if !prerelease_shown {
        for b in &mut catalog {
            b.games.retain(|g| g.prerelease.is_none());
        }
    }
    catalog
}

/// How Play starts one installed game.
pub enum Start {
    /// Through its store, as the store's own shortcut does.
    Store(Launch),
    /// From its own executable around its launcher (`[game.no_anticheat]`, its anti-cheat
    /// launcher, or `[game.direct_start]`), from the install `store` found.
    Direct { start: stores::DirectStart, store: &'static str },
}

impl Start {
    /// The store, or the store and what its start leaves out: its anti-cheat, or its launcher.
    fn label(&self) -> Arg {
        match self {
            Start::Store(l) => l.store.label().into(),
            Start::Direct { start, store } => match start.anticheat {
                Some(ac) => msg!("play.without_anticheat", store = *store, anticheat = ac).into(),
                None => msg!("play.without_launcher", store = *store).into(),
            },
        }
    }
}

/// What the stores have installed, by "<backend>/<game name>".
pub struct StoreInstalls {
    /// How to start each game Play can start. A game whose profile names how it starts
    /// around its launcher starts that way, and has no Play when that cannot be built.
    pub launches: BTreeMap<String, Start>,
    /// Every game a store lists as installed, whether or not Play can start it.
    pub on_disk: Vec<String>,
    /// The games Steam installed as their own Linux build, which Headstart cannot load into
    /// (`linux_build`).
    pub linux_builds: Vec<String>,
    tracking_only: Vec<String>,
    /// What could not be read along the way.
    problems: Vec<String>,
}

pub fn store_installs(app: &AppHandle) -> Result<StoreInstalls, String> {
    let catalog = shown_catalog(listed(app)?, PRERELEASE_SHOWN);
    let mut found = stores::scan();
    let mut problems = std::mem::take(&mut found.problems);
    let mut launches = BTreeMap::new();
    let mut on_disk = Vec::new();
    #[cfg_attr(windows, allow(unused_mut, reason = "Windows installs no Linux build"))]
    let mut linux_builds = Vec::new();
    #[cfg_attr(windows, allow(unused_mut, reason = "Windows installs no Linux build"))]
    let mut tracking_only = Vec::new();
    for b in &catalog {
        for g in &b.games {
            let key = format!("{}/{}", b.name, g.name);
            let listed = found.find(&g.stores);
            if matches!(listed, Ok(Some(_))) {
                on_disk.push(key.clone());
            }
            #[cfg(not(windows))]
            if let (Ok(Some(Launch { store: stores::Store::Steam, root: Some(root), .. })), Some(app)) = (&listed, g.stores.steam) {
                if crate::linux_build::installed_as_linux_build(root, app, &g.exes) {
                    if crate::linux_build::runs_natively(&b.name) {
                        tracking_only.push(key.clone());
                    } else {
                        linux_builds.push(key.clone());
                    }
                }
            }
            match listed {
                Ok(Some(l)) => {
                    // The catalog never gives a game both, and gives no_anticheat only with refused_anticheat.
                    let around = match (&g.no_anticheat, &g.direct_start) {
                        (Some(start), _) => g.refused_anticheat.map(|ac| (start, Some(ac))),
                        (None, Some(start)) => Some((start, None)),
                        (None, None) => None,
                    };
                    match around {
                        Some((start, anticheat)) => match stores::direct_start(&l, &g.stores, start, anticheat) {
                            Ok(start) => {
                                launches.insert(key, Start::Direct { start, store: l.store.label() });
                            }
                            // A dev build's row shares its game's store ids, so the game's own row says it.
                            Err(_) if g.dev_build => {}
                            Err(e) => problems.push(match anticheat {
                                Some(ac) => format!("{}: HeadStart will not start it without {ac}: {e}", g.name),
                                None => format!("{}: Play cannot start it around its launcher: {e}", g.name),
                            }),
                        },
                        None => {
                            launches.insert(key, Start::Store(l));
                        }
                    }
                }
                Ok(None) => {}
                Err(_) if g.dev_build => {}
                Err(e) => problems.push(format!("{}: {e}", g.name)),
            }
        }
    }
    Ok(StoreInstalls { launches, on_disk, linux_builds, tracking_only, problems })
}

#[derive(Serialize)]
pub struct Installed {
    /// How each game Play can start starts, by "<backend>/<game name>": the store, or the
    /// store and the anti-cheat or launcher Play starts it without.
    games: BTreeMap<String, Arg>,
    /// Every game a store lists as installed, Play or not.
    on_disk: Vec<String>,
    /// The games Steam installed as their own Linux build, which Headstart cannot load into.
    linux_builds: Vec<String>,
    tracking_only: Vec<String>,
    problems: Vec<String>,
}

#[tauri::command]
pub async fn installed_games(app: AppHandle) -> Result<Installed, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let StoreInstalls { launches, on_disk, linux_builds, tracking_only, problems } = store_installs(&app)?;
        Ok(Installed { games: launches.into_iter().map(|(k, l)| (k, l.label())).collect(), on_disk, linux_builds, tracking_only, problems })
    })
    .await
    .map_err(|e| e.to_string())?
}

/// A game Play started from its own executable without its anti-cheat (`stores::start_direct`).
pub struct Launched {
    pub child: std::process::Child,
    /// The anti-cheat launcher the start went around, as a file name.
    pub skips: String,
    /// Why Headstart stopped passing the tracker on to it: anti-cheat was found running
    /// while it was loaded. Once set it is never cleared for this run of the game.
    pub stopped: Option<Msg>,
    /// When reads of it began to fail, while they go on failing.
    pub unread_since: Option<Instant>,
}

impl App {
    /// For a game Play started without its anti-cheat: `Some(Ok)` when it is still running,
    /// was started by this process and no anti-cheat runs in or around it now, `Some(Err)`
    /// with the reason when one of those fails, `None` when Play did not start it.
    pub fn started_without_anticheat(&self, pid: u32) -> Option<Result<(), Msg>> {
        let mut launched = self.launched.lock();
        let l = launched.get_mut(&pid)?;
        if let Some(why) = &l.stopped {
            return Some(Err(why.clone()));
        }
        match l.child.try_wait() {
            Ok(None) => {}
            Ok(Some(_)) => return Some(Err(msg!("guard.play_closed"))),
            Err(e) => return Some(Err(msg!("guard.play_unknown").because(e))),
        }
        let skips = l.skips.clone();
        drop(launched);
        Some(match guard::check(pid, &skips, guard::StartedBy::This(std::process::id())) {
            None => Ok(()),
            Some(why) => Err(why),
        })
    }
}

/// Starts a game from its own executable around its launcher. One started without its
/// anti-cheat is started only once no anti-cheat is running, and its handle is kept.
pub fn start_direct(app: &AppHandle, start: stores::DirectStart) -> Result<(), Msg> {
    let Some(anticheat) = start.anticheat else {
        stores::start_direct(&start).map_err(|e| e.to_string())?;
        return Ok(());
    };
    let around = guard::around().map_err(|e| msg!("play.unchecked").because(e))?;
    if let Some(why) = guard::running_anticheat(&[], &around) {
        return Err(msg!("play.anticheat_running", why = why, anticheat = anticheat));
    }
    let child = stores::start_direct(&start).map_err(|e| e.to_string())?;
    app.state::<App>().launched.lock().insert(child.id(), Launched { child, skips: start.skips, stopped: None, unread_since: None });
    Ok(())
}

/// Starts a supported game through the store it is installed from, or for a game whose
/// profile names how it starts around its launcher, from its own executable with Headstart
/// as its parent, holding its handle when the start leaves its anti-cheat out. With `attach`, Headstart turns head tracking on in
/// the game once it comes up, Auto head tracking on or off (`play`); a game whose profile names
/// PunkBuster only with `accepted_warning`, the player's yes to its warning for this start, and
/// one whose profile warns about online play only with `accepted_online`, the player's yes to that
/// warning, asked before the game starts (`play_online_warning`).
/// A game whose head tracking is a package is started once that package is here
/// (`packages::bring_in`), so the answer waits for its download.
#[tauri::command]
pub async fn start_game(app: AppHandle, key: String, attach: bool, accepted_warning: bool, accepted_online: bool) -> Result<(), Msg> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || start(&app, &key, attach, (accepted_warning, accepted_online))).await.map_err(|e| e.to_string())?
}

/// `start_game`, on a thread that may block. `accepted` is its two answers.
pub fn start(app: &AppHandle, key: &str, attach: bool, accepted: (bool, bool)) -> Result<(), Msg> {
    let game = catalog_game(app, key)?;
    let watch = play::watch_for(&game, attach, accepted, PRERELEASE_SHOWN, Instant::now())?;
    let mut launches = store_installs(app)?.launches;
    let launch = launches.remove(key).ok_or_else(|| msg!("play.not_installed", game = &game.name))?;
    if let (true, Some(id)) = (attach, &game.package) {
        packages::bring_in(app, id, game.dev_build)?;
    }
    if attach {
        plugin_games::before_play(app, key)?;
    } else {
        plugin_games::before_play_without(app, key)?;
    }
    // The wait for the game counts from its start, not from the click a download followed.
    let watch = watch.since(Instant::now());
    let started = app.state::<App>().settings_with(|f| (f.stereo().enabled, f.vr()))
        .and_then(|(stereo, vr)| {
            let on = stereo || vr.enabled;
            let launch = for_headset(&game, launch, attach, vr);
            in_3d(&game, launch, attach && on, steam_user, steam_options)
        })
        .map_err(Msg::from)
        .and_then(|start| match start {
            Start::Store(l) => stores::launch(&l).map_err(|e| e.to_string().into()),
            Start::Direct { start, .. } => start_direct(app, start),
        });
    if let Err(e) = started {
        plugin_games::not_started(key);
        return Err(e);
    }
    app.state::<App>().plays.lock().watch(key.to_string(), watch);
    Ok(())
}

// Steam can choose the native VR entry when a headset is connected. SteamVR then
// asks the game to quit when HeadStart requests the scene for its own eyes.
pub(super) fn for_headset(game: &CatalogGame, mut launch: Start, attach: bool, vr: crate::vr::Vr) -> Start {
    if attach && vr.enabled && (!cfg!(windows) || vr.mode == crate::vr::Mode::Inside) {
        if let (Start::Store(l), Some(id), Some(option)) = (&mut launch, game.stores.steam, game.steam_flat_option) {
            if l.store == stores::Store::Steam {
                l.file = format!("steam://launch/{id}/option{option}");
            }
        }
    }
    launch
}

/// The account that is logged in to Steam, None while Steam does not run.
#[cfg(windows)]
fn steam_user() -> Result<Option<u32>, String> {
    let runs = process::list_all().map_err(|e| e.to_string())?.iter().any(|(_, name)| name.eq_ignore_ascii_case("steam.exe"));
    if runs { stores::steam_user() } else { Ok(None) }
}

/// Play starts no game with arguments of its own on Linux, where the game needs Proton around it.
#[cfg(not(windows))]
fn steam_user() -> Result<Option<u32>, String> {
    Ok(None)
}

fn steam_options(user: u32, app: u32) -> Result<Option<String>, String> {
    let root = stores::steam_root()?.ok_or("Steam does not say where it is installed")?;
    stores::steam_launch_options(&root, user, app)
}

/// With 3D or VR `on`, a game that would come up with whatever the player last answered Steam is started
/// with what its profile says 3D takes (`[game] stereo_args`), after the player's own launch options.
fn in_3d(
    game: &CatalogGame,
    launch: Start,
    on: bool,
    user: impl FnOnce() -> Result<Option<u32>, String>,
    options: impl FnOnce(u32, u32) -> Result<Option<String>, String>,
) -> Result<Start, String> {
    let (Some(args), true, Some(app)) = (&game.stereo_args, on, game.stores.steam) else { return Ok(launch) };
    let launch = match launch {
        Start::Store(l) if l.store == stores::Store::Steam => l,
        other => return Ok(other),
    };
    // The game cannot do without Steam, which starts itself only when it is asked for the game.
    let Some(user) = user()? else {
        crate::applog::line(&format!("play: nobody is logged in to Steam, so {} is started through it, and may ask what to draw with", game.name));
        return Ok(Start::Store(launch));
    };
    let mut all = own_options(&game.name, options(user, app), args);
    all.extend(args.iter().cloned());
    crate::applog::line(&format!("play: {} is started with {}", game.name, args.join(" ")));
    Ok(Start::Direct { start: stores::start_with(&launch, &game.stores, &game.exes[0], &all)?, store: launch.store.label() })
}

/// The player's own launch options for the game, but for a renderer, which `ours` names. The log says so of
/// those that are left out.
fn own_options(name: &str, set: Result<Option<String>, String>, ours: &[String]) -> Vec<String> {
    let left_out = |why: &str| crate::applog::line(&format!("play: the launch options Steam has for {name} are not used: {why}"));
    let options = match set {
        Ok(Some(options)) => options,
        Ok(None) => return Vec::new(),
        Err(e) => {
            left_out(&e);
            return Vec::new();
        }
    };
    let Some(mut args) = stores::launch_arguments(&options) else {
        left_out("they are a command line of the player's own");
        return Vec::new();
    };
    let renderer = |a: &String| a.to_ascii_lowercase().starts_with("-force-");
    if ours.iter().any(renderer) && args.iter().any(renderer) {
        left_out("they choose what to draw with; the rest of them is used");
        args.retain(|a| !renderer(a));
    }
    args
}

/// The warning about playing the game `key` online, a paragraph each, for the player to answer
/// before Play starts it; None for a game whose profile has none.
#[tauri::command]
pub async fn play_online_warning(app: AppHandle, key: String) -> Result<Option<Vec<Msg>>, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        let game = catalog_game(&app, &key)?;
        Ok(game.online_warning.as_ref().map(|w| crate::online::before_play(&game.name, w, crate::language::shown())))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The games Play started that are on their way, and the starts that did not start or that
/// Play could not turn head tracking on in.
#[tauri::command]
pub fn play_state(state: State<'_, App>) -> play::View {
    state.plays.lock().view()
}

/// The player closed the line about a start Play could not turn on.
#[tauri::command]
pub fn play_dismiss(state: State<'_, App>, key: String) {
    state.plays.lock().dismiss(&key);
}

/// The running system for Play's watch.
struct PlayWorld<'a> {
    app: &'a AppHandle,
    backends: &'a Backends,
    own: u32,
}

impl play::World for PlayWorld<'_> {
    fn windowed(&self) -> Result<Vec<(u32, String)>, String> {
        let list = process::list_windowed().map_err(|e| e.to_string())?;
        // The list names a process by its executable's stem, the profiles by its file name. One
        // whose path could not be read keeps the list's stand-in, which no profile names.
        Ok(list
            .into_iter()
            .filter(|w| w.pid != self.own)
            .map(|w| {
                let file = w.exe_path.as_deref().and_then(|p| std::path::Path::new(p).file_name()).map(|f| f.to_string_lossy().into_owned());
                (w.pid, file.unwrap_or(w.name))
            })
            .collect())
    }

    fn running(&self) -> Result<Vec<(u32, String)>, String> {
        process::list_all().map_err(|e| e.to_string())
    }

    fn claimed(&self, pid: u32) -> Result<play::Claimed, String> {
        let probe = process::probe(pid).map_err(|e| e.to_string())?;
        let catalog = self.app.state::<packages::Packages>().catalog();
        let (id, _) = self.backends.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
        let profile = match (&id.dll, id.info.profile) {
            (Some(_), Some(Profiled::Named { path, .. })) => Some(path),
            _ => None,
        };
        Ok(play::Claimed { profile, loaded: self.backends.any_loaded(&probe.module_names) })
    }

    fn turn_on(&self, pid: u32, accepted_warning: bool, dev_build: bool) -> Result<play::TurnedOn, Msg> {
        if dev_build {
            packages::started_from_dev_tile(self.app, pid)?;
        }
        let turned = enable_by_hand(self.app, pid, false, accepted_warning);
        // A game this did not turn on (already on with the released package, say) is not one
        // that loads the dev build if it is loaded into again.
        if dev_build && turned.is_err() {
            packages::not_from_dev_tile(self.app, pid);
        }
        turned.map(|t| match t {
            crate::enable::Turned::On { .. } => play::TurnedOn::On,
            crate::enable::Turned::Waiting(why) => play::TurnedOn::Waiting(why),
        })
    }

    fn note(&self, pid: u32, note: Msg) {
        self.app.state::<App>().auto_done.lock().insert(pid, Some(note));
    }

    fn started_without(&self, pid: u32, name: &str) {
        // Auto head tracking looks at a process once; this one it leaves alone, saying nothing in front of it.
        self.app.state::<App>().auto_done.lock().entry(pid).or_insert(None);
        plugin_games::settle_offer(pid);
        if let Err(e) = crate::online::started_without(self.app, pid, name) {
            crate::applog::line(&format!("online warning: {name} (process {pid}) started without head tracking, but that could not be kept: {e}"));
        }
    }
}

/// One look for the games Play started (`play::step`).
pub fn play_step(app: &AppHandle, own: u32) {
    let state = app.state::<App>();
    if !state.plays.lock().waiting() {
        return;
    }
    let backends = backends(app).expect("Play started a game from a profile, so the backends loaded");
    for line in play::step(&state.plays, &PlayWorld { app, backends: &backends, own }, Instant::now()) {
        crate::applog::line(&line);
    }
}

/// How often a game Play started without its anti-cheat is checked again while loaded.
pub const ANTICHEAT_RECHECK: Duration = Duration::from_secs(2);

/// Looks again at each game Play started without its anti-cheat, loaded into or not. One
/// where anti-cheat is now found running gets nothing more passed on from the tracker,
/// is never loaded into again in this run, and says why; the backend stops tracking in it
/// on its own too. Games that have closed are let go of.
pub fn watch_launched(app: &AppHandle) {
    let state = app.state::<App>();
    let pids: Vec<u32> = {
        let mut launched = state.launched.lock();
        launched.retain(|_, l| matches!(l.child.try_wait(), Ok(None)));
        launched.iter().filter(|(_, l)| l.stopped.is_none()).map(|(pid, _)| *pid).collect()
    };
    for pid in pids {
        let seen = guard::check_loaded(pid);
        let why = {
            let mut launched = state.launched.lock();
            let Some(l) = launched.get_mut(&pid) else { continue };
            if let guard::Recheck::Unread(e) = &seen {
                if l.unread_since.is_none() {
                    crate::applog::line(&format!("anti-cheat check: process {pid} could not be read ({e}); tracking goes on unless that lasts {} s", guard::UNREAD_FOR.as_secs()));
                }
            }
            let Some(why) = guard::stop_reason(seen, &mut l.unread_since, Instant::now()) else { continue };
            why
        };
        let note = msg!("guard.stopped", why = why);
        if let Some(l) = state.launched.lock().get_mut(&pid) {
            l.stopped = Some(note.clone());
        }
        state.stop_game(pid);
        state.auto_done.lock().insert(pid, Some(note));
        state.reconcile();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_games_page_lists_pre_release_games_only_where_they_are_shown() {
        let game = |text: &str| catalog::parse_profile("x.toml", text).unwrap();
        let both = vec![CatalogBackend {
            name: "unreal".into(),
            label: "Unreal".into(),
            games: vec![
                game("[game]\nname = \"A\"\nexe = \"a.exe\"\n"),
                game("[game]\nname = \"B\"\nexe = \"b.exe\"\nprerelease = \"the gun swings\"\n"),
            ],
            others: Vec::new(),
            packages: Vec::new(),
        }];
        let names = |c: Vec<CatalogBackend>| c[0].games.iter().map(|g| g.name.clone()).collect::<Vec<_>>();
        assert_eq!(names(shown_catalog(both.clone(), false)), ["A"]);
        assert_eq!(names(shown_catalog(both, true)), ["A", "B"]);
    }

    /// What [`in_3d`] makes of a Steam game that is started with -force-d3d11 in 3D.
    fn started(on: bool, user: Option<u32>, options: Result<Option<String>, String>) -> Start {
        let root = std::env::temp_dir().join(format!("headstart-stereo-args-{}-{:?}", std::process::id(), std::thread::current().id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("A.exe"), b"").unwrap();
        let game = catalog::parse_profile("x.toml", "[game]\nname = \"A\"\nexe = \"A.exe\"\nsteam = 5\nstereo_args = [\"-force-d3d11\"]\n").unwrap();
        let steam = Launch { store: stores::Store::Steam, file: "steam://rungameid/5".into(), args: None, root: Some(root.clone()) };
        let start = in_3d(&game, Start::Store(steam), on, || Ok(user), |user, app| {
            assert_eq!((user, app), (7, 5));
            options
        });
        std::fs::remove_dir_all(&root).unwrap();
        start.unwrap()
    }

    fn args(start: Start) -> Vec<String> {
        let Start::Direct { start, store } = start else { panic!("it goes through Steam") };
        assert_eq!((start.exe.file_name().unwrap().to_str(), start.steam_app, store), (Some("A.exe"), Some(5), "Steam"));
        start.args
    }

    #[test]
    fn a_game_that_asks_what_to_draw_with_is_started_with_what_3d_takes() {
        assert_eq!(args(started(true, Some(7), Ok(None))), ["-force-d3d11"]);
    }

    #[test]
    fn the_players_own_launch_options_go_with_it_but_for_the_renderer() {
        let with = |o: &str| args(started(true, Some(7), Ok(Some(o.into()))));
        assert_eq!(with("-nolog -name \"A B\""), ["-nolog", "-name", "A B", "-force-d3d11"]);
        assert_eq!(with("-force-vulkan -nolog"), ["-nolog", "-force-d3d11"]);
        assert_eq!(with("tool.exe %command% -nolog"), ["-force-d3d11"]);
        assert_eq!(args(started(true, Some(7), Err("it cannot be read".into()))), ["-force-d3d11"]);
    }

    #[test]
    fn a_game_starts_through_steam_as_ever_with_3d_and_vr_off_or_nobody_logged_in() {
        assert!(matches!(started(false, Some(7), Ok(None)), Start::Store(_)));
        assert!(matches!(started(true, None, Ok(None)), Start::Store(_)));
    }

    #[test]
    fn a_start_without_head_tracking_or_that_fails_goes_the_way_it_says() {
        // `start` needs a running app, so this reads it: `attach` counts, and no way out goes past `not_started`.
        let source = include_str!("launch.rs").replace("\r\n", "\n");
        let body = source.split("pub fn start(app: &AppHandle").nth(1).unwrap().split("\n}\n").next().unwrap();
        let after = body.split("// The wait for the game counts from its start").nth(1).unwrap();
        assert!(after.contains("in_3d(&game, launch, attach && on,"));
        let before = after.split("plugin_games::not_started(key);").next().unwrap();
        assert!(!before.contains("?;") && !before.contains("? {"), "{before}");
    }

    #[test]
    fn steam_starts_the_desktop_entry_when_headstart_supplies_the_vr_scene() {
        let mut vr = crate::settings::File::default().vr();
        vr.enabled = true;
        for (profile, id) in [
            ("unity/profiles/Subnautica", 264710),
            ("unity/profiles/SubnauticaZero", 848450),
            ("unity/profiles/TheForest", 242760),
            ("unreal/profiles/acr", 3917090),
            ("kunos/profiles/AssettoCorsaEVO", 3058630),
            ("nms/profiles/NMS", 275850),
        ] {
            let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join(format!("../native/{profile}.toml"));
            let game = catalog::parse_profile(profile, &std::fs::read_to_string(path).unwrap()).unwrap();
            let launch = Launch { store: stores::Store::Steam, file: format!("steam://rungameid/{id}"), args: None, root: Some("install".into()) };
            let Start::Store(actual) = for_headset(&game, Start::Store(launch.clone()), true, vr) else { panic!("{profile}") };
            assert_eq!(actual, Launch { file: format!("steam://launch/{id}/option0"), ..launch }, "{profile}");
        }
    }

    #[test]
    fn ordinary_launches_keep_the_store_choice() {
        let mut game = catalog::parse_profile("x.toml", "[game]\nname = \"A\"\nsteam = 5\nsteam_flat_option = 2").unwrap();
        let mut vr = crate::settings::File::default().vr();
        let steam = Launch { store: stores::Store::Steam, file: "steam://rungameid/5".into(), args: None, root: None };
        let start = |g: &CatalogGame, l: &Launch, attach, vr| {
            let Start::Store(actual) = for_headset(g, Start::Store(l.clone()), attach, vr) else { panic!("expected a store launch") };
            actual
        };
        assert_eq!(start(&game, &steam, true, vr), steam);
        vr.enabled = true;
        assert_eq!(start(&game, &steam, false, vr), steam);
        let gog = Launch { store: stores::Store::Gog, file: "GOG".into(), ..steam.clone() };
        assert_eq!(start(&game, &gog, true, vr), gog);
        vr.mode = crate::vr::Mode::Screen;
        let expected = if cfg!(windows) { "steam://rungameid/5" } else { "steam://launch/5/option2" };
        assert_eq!(start(&game, &steam, true, vr).file, expected);
        vr.mode = crate::vr::Mode::Inside;
        game.steam_flat_option = None;
        assert_eq!(start(&game, &steam, true, vr), steam);
    }

    #[test]
    fn peak_is_started_on_directx_11_in_3d_and_vr() {
        let text = std::fs::read_to_string(std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../native/unity/profiles/PEAK.toml")).unwrap();
        assert_eq!(catalog::parse_profile("PEAK.toml", &text).unwrap().stereo_args, Some(vec!["-force-d3d11".to_string()]));
    }
}
