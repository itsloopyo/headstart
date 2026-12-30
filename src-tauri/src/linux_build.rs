// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A supported game running its own Linux build, which Headstart cannot load into: Steam runs a
//! game's Linux build where it has one, unless the player set it to run through Proton, and
//! Headstart's backends are Windows DLLs, loaded into the Windows build under Proton. The Java
//! games and the truck simulators are not among them: their Linux builds take head tracking too. Owner, 2026-12-10: a game must not
//! silently go without head tracking, so Headstart says so in front of it, once while it runs,
//! and the Games page says so on the game's tile (`launch::store_installs`, `installed_as_linux_build`).

use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, TryRecvError};
use std::sync::OnceLock;
use std::time::{Duration, Instant, SystemTime};

use headstart_core::catalog::CatalogBackend;
use headstart_core::package::Kind;
use headstart_core::{process, scs, stores};
use parking_lot::Mutex;
use tauri::{AppHandle, Manager};

use crate::alert::{self, Said};
use crate::{applog, launch, App};

/// Whether `backend`'s games have head tracking in their own Linux builds: Java games, and those
/// that load HeadStart's plugin themselves.
pub fn runs_natively(backend: &str) -> bool {
    backend == Kind::JavaAgent.backend() || backend == scs::BACKEND
}

/// The key under which the player turns this message off for the game with key `game`: one of
/// its own, so it leaves Auto head tracking's messages about the game on (`settings.rs` `quiet_games`).
pub fn quiet_key(game: &str) -> String {
    format!("{QUIET_PREFIX}{game}")
}

/// What `quiet_key` puts before the game's key.
pub const QUIET_PREFIX: &str = "linux:";

/// A game Headstart supports in its Windows build: its key on the Games page, `<backend>/<game>`,
/// and its name.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Game {
    pub key: String,
    pub name: String,
}

/// The game Steam app `app` is, when Headstart supports it only in its Windows build. A dev
/// build's row shares its game's store ids, so the game itself is the one named.
pub fn steam_game(catalog: &[CatalogBackend], app: u32) -> Option<Game> {
    catalog.iter().filter(|b| !runs_natively(&b.name)).find_map(|b| {
        b.games
            .iter()
            .find(|g| !g.dev_build && g.stores.steam == Some(app))
            .map(|g| Game { key: format!("{}/{}", b.name, g.name), name: g.name.clone() })
    })
}

/// Whether Steam installed `root`, the folder of Steam app `app`, as the game's Linux build
/// (`stores::is_linux_build`). The answer is kept until Steam next writes the app's manifest,
/// which it does whenever it installs, updates or starts the game: the look reads every folder
/// of a Linux build, and the Games page asks every time it comes to the front.
pub fn installed_as_linux_build(root: &Path, app: u32, exes: &[String]) -> bool {
    static KEPT: OnceLock<Mutex<BTreeMap<(PathBuf, Vec<String>), (SystemTime, bool)>>> = OnceLock::new();
    // steamapps/common/<folder> beside steamapps/appmanifest_<app>.acf.
    let written = root
        .parent()
        .and_then(Path::parent)
        .map(|steamapps| steamapps.join(format!("appmanifest_{app}.acf")))
        .and_then(|m| std::fs::metadata(m).and_then(|m| m.modified()).ok());
    let key = (root.to_path_buf(), exes.to_vec());
    let kept = KEPT.get_or_init(Mutex::default);
    if let Some(written) = written {
        if let Some((at, answer)) = kept.lock().get(&key) {
            if *at == written {
                return *answer;
            }
        }
    }
    let answer = stores::is_linux_build(root, exes);
    if let Some(written) = written {
        kept.lock().insert(key, (written, answer));
    }
    answer
}

/// How long a program is given to open its window before Headstart speaks up without one: a
/// game that draws through Wayland has none the X display knows of.
const WINDOW_WAIT: Duration = Duration::from_secs(20);
/// How long before a program whose Steam app could not be read is looked at again.
const RETRY: Duration = Duration::from_secs(60);

/// What is known of one program from a Steam library.
struct Seen {
    /// Its executable as /proc names it, which tells it from a later program given its id.
    link: PathBuf,
    first_seen: Instant,
    /// The supported game it is, or None for any other program (a game Headstart has no
    /// head tracking for, one of Steam's own tools).
    game: Option<Game>,
    /// For a program whose Steam app could not be read: when to read it again.
    retry_at: Option<Instant>,
}

/// Where Headstart's word about a game stands.
enum Told {
    /// Shown, or waiting its turn, in front of process `pid`; `heard` has the answer once the
    /// player gives one, and closes unanswered when the alert is dropped (its process closed).
    Waiting { pid: u32, heard: mpsc::Receiver<bool> },
    /// Answered, turned off by the player, or not to be shown again while the game runs.
    Done,
}

/// The watch's memory between looks.
#[derive(Default)]
pub struct Watch {
    seen: BTreeMap<u32, Seen>,
    /// The games Headstart has spoken up about, by key, while any process of them runs. A game
    /// that restarts between two looks counts as still running: it was told this sitting.
    told: BTreeMap<String, Told>,
}

/// Looks at the programs running from Steam's libraries, and speaks up in front of each supported
/// game found running its Linux build, once while it runs. Called every few seconds.
pub fn step(app: &AppHandle, watch: &mut Watch) {
    let now = Instant::now();
    watch.seen.retain(|_, s| s.retry_at.is_none_or(|at| now < at));
    let programs = match process::steam_native_programs(|pid, link| watch.seen.get(&pid).is_some_and(|s| s.link == link)) {
        Ok(programs) => {
            applog::settled("linux build listing");
            programs
        }
        Err(e) => {
            applog::line_when_changed("linux build listing", &format!("linux build: the running programs could not be listed, so a game's Linux build goes unnoticed: {e}"));
            return;
        }
    };
    // (A process id passed on to another program is another program.)
    watch.seen.retain(|pid, s| programs.iter().any(|p| p.pid == *pid && p.link == s.link));
    let mut catalog: Option<Vec<CatalogBackend>> = None;
    for p in &programs {
        let Some(exe) = &p.exe else { continue };
        let (game, retry_at) = match stores::steam_app_id(exe) {
            Ok(None) => (None, None),
            Ok(Some(id)) => {
                if catalog.is_none() {
                    match launch::listed(app) {
                        Ok(c) => catalog = Some(launch::shown_catalog(c, crate::PRERELEASE_SHOWN)),
                        Err(e) => {
                            applog::line_when_changed("linux build", &format!("linux build: the supported games could not be listed, so a game's Linux build goes unnoticed: {e}"));
                            return;
                        }
                    }
                }
                (steam_game(catalog.as_deref().expect("listed just above"), id.id), None)
            }
            Err(e) => {
                applog::line_when_changed("linux build", &format!("linux build: which Steam game process {} ({}) is could not be read: {e}", p.pid, exe.display()));
                (None, Some(now + RETRY))
            }
        };
        watch.seen.insert(p.pid, Seen { link: p.link.clone(), first_seen: now, game, retry_at });
    }
    let running: BTreeSet<&str> = watch.seen.values().filter_map(|s| s.game.as_ref()).map(|g| g.key.as_str()).collect();
    // A game none of whose processes runs is forgotten, and told again when it next starts.
    watch.told.retain(|k, _| running.contains(k.as_str()));
    hear(watch);
    let waiting: Vec<&Game> = watch.seen.values().filter_map(|s| s.game.as_ref()).filter(|g| !watch.told.contains_key(&g.key)).collect();
    if waiting.is_empty() {
        return;
    }
    // The window manager is asked only when there is a game to speak up about.
    let windows = process::titled_windows();
    let mut told = Vec::new();
    for game in waiting {
        if told.iter().any(|(k, _): &(String, Told)| *k == game.key) {
            continue;
        }
        let candidates = watch.seen.iter().filter(|(_, s)| s.game.as_ref().is_some_and(|g| g.key == game.key)).map(|(pid, s)| (*pid, windows.as_ref().map(|w| w.contains(pid)), now - s.first_seen));
        let Some(pid) = pick(candidates) else { continue };
        told.push((game.key.clone(), tell(app, pid, game)));
    }
    watch.told.extend(told);
}

/// Takes in the answers to what was shown. An alert dropped because the process it stood in front
/// of closed (a game's launcher that started the game and left) is shown again, in front of
/// another process of the game; one dropped while its process runs (its window could not come up)
/// is not, or it would be tried every look.
fn hear(watch: &mut Watch) {
    let mut dropped = Vec::new();
    for (key, told) in watch.told.iter_mut() {
        let Told::Waiting { pid, heard } = told else { continue };
        match heard.try_recv() {
            Err(TryRecvError::Empty) => {}
            Ok(_) => *told = Told::Done,
            Err(TryRecvError::Disconnected) if watch.seen.contains_key(pid) => *told = Told::Done,
            Err(TryRecvError::Disconnected) => dropped.push(key.clone()),
        }
    }
    for key in dropped {
        watch.told.remove(&key);
    }
}

/// The process of a game to speak up in front of, of `(pid, whether it has a window, how long it
/// has run)`: one with a window, the newest of those, so the game rather than a launcher that
/// started it; else, with none known to have one, the newest that has had time to open one.
fn pick(candidates: impl Iterator<Item = (u32, Option<bool>, Duration)>) -> Option<u32> {
    let all: Vec<_> = candidates.collect();
    let newest = |of: Vec<&(u32, Option<bool>, Duration)>| of.into_iter().min_by_key(|(_, _, ran)| *ran).map(|(pid, _, _)| *pid);
    newest(all.iter().filter(|(_, windowed, _)| *windowed == Some(true)).collect())
        .or_else(|| newest(all.iter().filter(|(_, _, ran)| *ran >= WINDOW_WAIT).collect()))
}

fn tell(app: &AppHandle, pid: u32, game: &Game) -> Told {
    applog::line(&format!("linux build: {} is running its Linux build (process {pid}), which HeadStart cannot load into", game.name));
    let key = quiet_key(&game.key);
    match app.state::<App>().settings_with(|f| f.quiet_game(&key)) {
        Ok(true) => return Told::Done,
        Ok(false) => {}
        Err(e) => applog::line(&format!("linux build: settings.toml could not be read, so the window in front of {} shows whether or not it was turned off: {e}", game.name)),
    }
    match alert::tell_heard(app, &game.name, Said::LinuxBuild, pid, Some(key)) {
        Ok(heard) => Told::Waiting { pid, heard },
        Err(e) => {
            applog::line(&format!("linux build: could not say in front of {} (process {pid}) that it runs its Linux build: {e}", game.name));
            Told::Done
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::catalog::CatalogGame;
    use headstart_core::stores::StoreIds;

    fn backend(name: &str, games: &[(&str, Option<u32>, bool)]) -> CatalogBackend {
        CatalogBackend {
            name: name.into(),
            label: name.into(),
            games: games
                .iter()
                .map(|(g, steam, dev_build)| CatalogGame { name: (*g).into(), stores: StoreIds { steam: *steam, ..StoreIds::default() }, dev_build: *dev_build, ..CatalogGame::default() })
                .collect(),
            others: Vec::new(),
            packages: Vec::new(),
        }
    }

    #[test]
    fn a_steam_app_is_a_game_supported_only_in_its_windows_build() {
        let catalog = [
            backend("java", &[("Project Zomboid", Some(108600), false)]),
            backend("hpl", &[("Amnesia: The Dark Descent (dev build)", Some(57300), true), ("Amnesia: The Dark Descent", Some(57300), false), ("Penumbra", None, false)]),
        ];
        assert_eq!(steam_game(&catalog, 57300), Some(Game { key: "hpl/Amnesia: The Dark Descent".into(), name: "Amnesia: The Dark Descent".into() }));
        assert_eq!(steam_game(&catalog, 108600), None, "HeadStart loads into a Java game's Linux build");
        assert_eq!(steam_game(&catalog, 1391110), None, "Steam's own runtime, or a game HeadStart does not support");
    }

    #[test]
    fn it_speaks_up_in_front_of_the_newest_windowed_process_or_once_one_has_had_time_for_a_window() {
        let s = Duration::from_secs;
        // The launcher has a window and the game it started has just opened its own.
        assert_eq!(pick([(10, Some(true), s(30)), (11, Some(true), s(2))].into_iter()), Some(11));
        assert_eq!(pick([(10, Some(true), s(30)), (11, Some(false), s(2))].into_iter()), Some(10));
        assert_eq!(pick([(10, Some(false), s(5))].into_iter()), None);
        assert_eq!(pick([(10, None, s(5))].into_iter()), None);
        assert_eq!(pick([(10, Some(false), WINDOW_WAIT), (11, None, s(5))].into_iter()), Some(10));
        assert_eq!(pick(std::iter::empty()), None);
    }

    fn waiting(pid: u32) -> (mpsc::Sender<bool>, Told) {
        let (tx, heard) = mpsc::channel();
        (tx, Told::Waiting { pid, heard })
    }

    fn seen(pid: u32) -> (u32, Seen) {
        (pid, Seen { link: PathBuf::from("/x"), first_seen: Instant::now(), game: None, retry_at: None })
    }

    #[test]
    fn an_alert_dropped_with_its_process_is_shown_again_and_one_answered_or_failed_is_not() {
        let mut watch = Watch::default();
        let (answered, t) = waiting(1);
        watch.told.insert("a".into(), t);
        let (launcher_closed, t) = waiting(2);
        watch.told.insert("b".into(), t);
        let (window_failed, t) = waiting(3);
        watch.told.insert("c".into(), t);
        let (_open, t) = waiting(4);
        watch.told.insert("d".into(), t);
        watch.seen.extend([seen(1), seen(3), seen(4)]);
        answered.send(false).unwrap();
        drop(launcher_closed);
        drop(window_failed);
        hear(&mut watch);
        assert!(matches!(watch.told.get("a"), Some(Told::Done)));
        assert!(!watch.told.contains_key("b"), "its process closed, so another of the game's is told");
        assert!(matches!(watch.told.get("c"), Some(Told::Done)), "its process runs, so it is not tried every look");
        assert!(matches!(watch.told.get("d"), Some(Told::Waiting { .. })));
    }

    #[test]
    fn the_linux_build_s_message_is_turned_off_apart_from_auto_inject_s() {
        assert_eq!(quiet_key("hpl/Amnesia: The Dark Descent"), "linux:hpl/Amnesia: The Dark Descent");
        // The settings take it as one of their game keys.
        let edit = crate::settings::Edit::Set { setting: crate::settings::Setting::QuietGame(quiet_key("hpl/Amnesia: The Dark Descent")) };
        let app = crate::testing::auto_app();
        app.change_settings(&edit).unwrap();
        assert!(app.settings_with(|f| f.quiet_game("linux:hpl/Amnesia: The Dark Descent")).unwrap());
        assert!(!app.settings_with(|f| f.quiet_game("hpl/Amnesia: The Dark Descent")).unwrap(), "Auto head tracking's message stays on");
    }

    #[test]
    fn a_linux_build_is_kept_until_steam_writes_the_app_s_manifest() {
        use std::os::unix::fs::PermissionsExt;
        let steamapps = std::env::temp_dir().join(format!("headstart-kept-{}/steamapps", std::process::id()));
        let root = steamapps.join("common/Game");
        std::fs::create_dir_all(&root).unwrap();
        let manifest = steamapps.join("appmanifest_7.acf");
        std::fs::write(&manifest, "x").unwrap();
        let mut program = vec![0u8; 64];
        program[..6].copy_from_slice(b"\x7fELF\x02\x01");
        program[16] = 2;
        std::fs::write(root.join("game"), &program).unwrap();
        std::fs::set_permissions(root.join("game"), std::fs::Permissions::from_mode(0o755)).unwrap();
        let exes = vec!["Game.exe".to_string()];
        assert!(installed_as_linux_build(&root, 7, &exes));
        std::fs::write(root.join("Game.exe"), "MZ").unwrap();
        assert!(installed_as_linux_build(&root, 7, &exes), "kept while the manifest is as it was");
        let later = std::fs::metadata(&manifest).unwrap().modified().unwrap() + Duration::from_secs(5);
        std::fs::File::options().write(true).open(&manifest).unwrap().set_modified(later).unwrap();
        assert!(!installed_as_linux_build(&root, 7, &exes), "Steam wrote the manifest: looked at again");
        std::fs::remove_dir_all(steamapps.parent().unwrap()).unwrap();
    }
}
