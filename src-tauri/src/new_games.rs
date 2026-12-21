// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Telling the player about games Headstart newly supports. `known-games.toml`, beside
//! settings.toml, records the day each released game was first listed here, the new ones the
//! tray has not told of yet and the new ones the Games page has not shown yet.
//!
//! A game is new the first time this Headstart lists it as released: a profile an update
//! brought, a package the catalog added, or a pre-release profile that came out of pre-release.
//! The first look, with no file yet, records every game as known and tells of none, so a
//! fresh install or the first Headstart with this file announces nothing. That look waits for
//! a package catalog, since package games would otherwise count as new once it came. Games are
//! known by name, so a game whose profile or package takes another name counts as new.
//!
//! While Headstart is in the tray or behind other windows, with no game Headstart turned on
//! running (mouse look included), a notification names how many games are new and how many of
//! them a store has installed. With the window in front the Games page shows them instead. The
//! Games page shows them until dismissed, whether or not the notification came.

use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::time::Duration;

use headstart_core::catalog::CatalogBackend;
use headstart_core::locale::Msg;
use headstart_core::msg;
use parking_lot::Mutex;
use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Emitter, Manager, State};

use crate::{launch, packages, settings, tray, App};

const FILE_NAME: &str = "known-games.toml";
const VERSION: i64 = 1;
const HEADER: &str = "# The games HeadStart has listed, by the day each was first listed here. HeadStart rewrites this file.\n";
const LOOK_EVERY: Duration = Duration::from_secs(30);

/// The file as written.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Known {
    version: i64,
    /// New games the tray has not told of yet.
    untold: BTreeSet<String>,
    /// New games the Games page has not shown yet, until the player dismisses them.
    unshown: BTreeSet<String>,
    /// Every released game this Headstart has listed, by name, with the day (YYYY-MM-DD, local
    /// time) it was first listed.
    first_listed: BTreeMap<String, String>,
}

impl Known {
    /// Every game in `names`, known from `today`, none of them new.
    fn seeded(names: &BTreeSet<String>, today: &str) -> Known {
        Known {
            version: VERSION,
            first_listed: names.iter().map(|n| (n.clone(), today.to_string())).collect(),
            ..Known::default()
        }
    }

    /// Records the games in `names` not listed before as new on `today`, and returns them.
    fn add(&mut self, names: &BTreeSet<String>, today: &str) -> Vec<String> {
        let fresh: Vec<String> = names.iter().filter(|n| !self.first_listed.contains_key(*n)).cloned().collect();
        for name in &fresh {
            self.first_listed.insert(name.clone(), today.to_string());
            self.untold.insert(name.clone());
            self.unshown.insert(name.clone());
        }
        fresh
    }

    fn told(&mut self, names: &[String]) {
        for name in names {
            self.untold.remove(name);
        }
    }

    /// The Games page showed `names` and the player dismissed them: the tray need not tell of
    /// them either.
    fn shown(&mut self, names: &[String]) {
        for name in names {
            self.unshown.remove(name);
            self.untold.remove(name);
        }
    }

    fn parse(text: &str) -> Result<Known, String> {
        let known: Known = toml::from_str(text).map_err(|e| e.to_string())?;
        if known.version != VERSION {
            return Err(format!("its version is {}; this HeadStart reads version {VERSION}", known.version));
        }
        for (name, day) in &known.first_listed {
            if !is_day(day) {
                return Err(format!("first_listed gives {name:?} the day {day:?}, which is not YYYY-MM-DD"));
            }
        }
        for (list, names) in [("untold", &known.untold), ("unshown", &known.unshown)] {
            if let Some(name) = names.iter().find(|n| !known.first_listed.contains_key(*n)) {
                return Err(format!("{list} names {name:?}, which first_listed does not"));
            }
        }
        Ok(known)
    }

    fn text(&self) -> String {
        format!("{HEADER}{}", toml::to_string(self).expect("known games always serialize"))
    }
}

fn is_day(day: &str) -> bool {
    let b = day.as_bytes();
    b.len() == 10 && b[4] == b'-' && b[7] == b'-' && b.iter().enumerate().all(|(i, c)| i == 4 || i == 7 || c.is_ascii_digit())
}

/// The file as read: missing until the first look writes it.
enum Slot {
    Unread,
    Missing,
    Read(Known),
    Unreadable(String),
}

pub struct NewGames {
    path: PathBuf,
    slot: Mutex<Slot>,
}

impl NewGames {
    fn new(path: PathBuf) -> NewGames {
        NewGames { path, slot: Mutex::new(Slot::Unread) }
    }

    fn read(path: &Path) -> Slot {
        match std::fs::read_to_string(path) {
            Ok(text) => match Known::parse(&text) {
                Ok(known) => Slot::Read(known),
                Err(e) => Slot::Unreadable(format!("HeadStart could not read {}: {e}", path.display())),
            },
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Slot::Missing,
            Err(e) => Slot::Unreadable(format!("HeadStart could not read {}: {e}", path.display())),
        }
    }

    fn slot(&self) -> parking_lot::MutexGuard<'_, Slot> {
        let mut slot = self.slot.lock();
        if matches!(*slot, Slot::Unread) {
            *slot = NewGames::read(&self.path);
        }
        slot
    }

    /// What `f` makes of the file, None while it is missing.
    fn read_with<R>(&self, f: impl FnOnce(Option<&Known>) -> R) -> Result<R, String> {
        match &*self.slot() {
            Slot::Unread => unreachable!("read by slot()"),
            Slot::Unreadable(why) => Err(why.clone()),
            Slot::Missing => Ok(f(None)),
            Slot::Read(known) => Ok(f(Some(known))),
        }
    }

    /// Changes the file with `f`, writing it before the copy here changes, so a write that fails
    /// leaves both as they were. Refused while the file could not be read: it is never written
    /// over then.
    fn change<R>(&self, f: impl FnOnce(Option<&Known>) -> Result<(Known, R), String>) -> Result<R, String> {
        let mut slot = self.slot();
        let (next, out) = match &*slot {
            Slot::Unread => unreachable!("read by slot()"),
            Slot::Unreadable(why) => return Err(why.clone()),
            Slot::Missing => f(None)?,
            Slot::Read(known) => f(Some(known))?,
        };
        if !matches!(&*slot, Slot::Read(known) if *known == next) {
            settings::write_toml(&self.path, &next.text())?;
            *slot = Slot::Read(next);
        }
        Ok(out)
    }
}

/// The released games the Games page lists from a catalog, by name: no pre-release profile and no
/// package's dev build. A game two backends list (its 32 and 64 bit builds) is one game.
fn released(catalog: Vec<CatalogBackend>, windows: bool) -> BTreeSet<String> {
    launch::shown_catalog(catalog, false, windows).into_iter().flat_map(|b| b.games).filter(|g| !g.dev_build).map(|g| g.name).collect()
}

/// This PC's local date as YYYY-MM-DD.
fn today() -> String {
    let t = crate::clock::now();
    format!("{:04}-{:02}-{:02}", t.year, t.month, t.day)
}

/// The notification's title and text, for `total` new games of which `installed` are installed.
pub fn notice(total: usize, installed: usize) -> (Msg, Msg) {
    let title = match installed {
        0 => msg!("notice.games.new", count = total),
        n if n == total => msg!("notice.games.yours", count = n),
        n => msg!("notice.games.some_yours", count = total, yours = n),
    };
    (title, msg!("notice.games.text", count = total))
}

pub fn start(app: &AppHandle) -> Result<(), String> {
    app.manage(NewGames::new(settings::dir()?.join(FILE_NAME)));
    let handle = app.clone();
    std::thread::Builder::new()
        .name("new-games".into())
        .spawn(move || loop {
            if let Err(e) = look(&handle) {
                crate::applog::line_when_changed("new-games", &format!("new games: {e}"));
            }
            std::thread::sleep(LOOK_EVERY);
        })
        .map_err(|e| e.to_string())?;
    Ok(())
}

/// Where new games the tray has not told of are told of.
#[derive(Debug, PartialEq)]
enum Tell {
    /// None of them is still listed; they are settled without a word.
    Nobody,
    /// A game Headstart turned on is running: they wait until it closes.
    Later,
    /// The window is in front, so the Games page shows them.
    Page,
    /// A notification from the tray names how many of them are still listed.
    Tray,
}

fn tell(untold_listed: usize, game_on: bool, window_in_front: bool) -> Tell {
    match (untold_listed, game_on, window_in_front) {
        (0, _, _) => Tell::Nobody,
        (_, true, _) => Tell::Later,
        (_, _, true) => Tell::Page,
        _ => Tell::Tray,
    }
}

/// How many of `names` a store lists as installed, from its "<backend>/<game name>" keys.
fn installed(names: &[String], on_disk: &[String]) -> usize {
    names.iter().filter(|name| on_disk.iter().any(|key| key.split_once('/').is_some_and(|(_, n)| n == name.as_str()))).count()
}

/// Records the games listed for the first time, and has the tray tell of new ones once the
/// player is not in a game and the window is not in front.
fn look(app: &AppHandle) -> Result<(), String> {
    let state = app.state::<App>();
    // Nothing runs while settings.toml does not read, and a fresh install has no package
    // catalog until its first fetch.
    if state.ready().is_err() || app.state::<packages::Packages>().catalog().is_none() {
        return Ok(());
    }
    let names = released(launch::listed(app)?, cfg!(windows));
    let day = today();
    let new_games = app.state::<NewGames>();
    let seen = new_games.change(|known| {
        Ok(match known {
            None => (Known::seeded(&names, &day), None),
            Some(known) => {
                let mut next = known.clone();
                let fresh = next.add(&names, &day);
                let untold: Vec<String> = next.untold.iter().cloned().collect();
                (next, Some((fresh, untold)))
            }
        })
    })?;
    let Some((fresh, untold)) = seen else {
        crate::applog::line(&format!("new games: recorded the {} games listed as known", names.len()));
        return Ok(());
    };
    if !fresh.is_empty() {
        crate::applog::line(&format!("new games: listed for the first time: {}", fresh.join(", ")));
        if let Err(e) = app.emit("new-games", ()) {
            crate::applog::line(&format!("new games: could not tell the window about them: {e}"));
        }
    }
    if untold.is_empty() {
        return Ok(());
    }
    let listed: Vec<String> = untold.iter().filter(|n| names.contains(*n)).cloned().collect();
    let game_on = !state.relays.lock().is_empty();
    let game_on = game_on || state.mouse_look.lock().as_ref().is_some_and(|r| r.running());
    let window = app.get_webview_window("main").expect("the main window exists");
    let in_front = window.is_visible().map_err(|e| e.to_string())?
        && !window.is_minimized().map_err(|e| e.to_string())?
        && state.window_focused.load(std::sync::atomic::Ordering::Relaxed);
    let how = tell(listed.len(), game_on, in_front);
    if how == Tell::Later {
        return Ok(());
    }
    let words = if how == Tell::Tray { Some(notice(listed.len(), installed(&listed, &launch::store_installs(app)?.on_disk))) } else { None };
    // Recorded before the notification shows: a write that fails then shows nothing, rather
    // than the same notification every pass.
    new_games.change(|known| {
        let mut next = known.ok_or("known-games.toml went missing")?.clone();
        next.told(&untold);
        Ok((next, ()))
    })?;
    match (how, words) {
        (Tell::Tray, Some((title, text))) => {
            tray::tell_new_games(&title, &text).map_err(|e| format!("the notification of {} new games did not show: {e}", listed.len()))?;
            crate::applog::line(&format!("new games: a notification said \"{title}\""));
        }
        (Tell::Page, _) => crate::applog::line(&format!("new games: the window is in front, so the Games page shows the {} new games", listed.len())),
        _ => {}
    }
    Ok(())
}

#[derive(Serialize)]
pub struct NewGamesView {
    /// The new games the Games page has not shown yet.
    unshown: Vec<String>,
    /// Every released game this Headstart has listed, by the day it was first listed. Empty
    /// until the first look has recorded them.
    first_listed: BTreeMap<String, String>,
}

#[tauri::command]
pub fn new_games(new_games: State<'_, NewGames>) -> Result<NewGamesView, String> {
    new_games.read_with(|known| match known {
        None => NewGamesView { unshown: Vec::new(), first_listed: BTreeMap::new() },
        Some(k) => NewGamesView { unshown: k.unshown.iter().cloned().collect(), first_listed: k.first_listed.clone() },
    })
}

/// The player dismissed the new games the Games page showed.
#[tauri::command]
pub fn dismiss_new_games(new_games: State<'_, NewGames>, names: Vec<String>) -> Result<(), String> {
    new_games.change(|known| {
        let mut next = known.ok_or("HeadStart has not recorded which games it lists yet")?.clone();
        next.shown(&names);
        Ok((next, ()))
    })
}

/// Tells the window to show the Games page, for a click on the notification.
pub fn open_games_page(app: &AppHandle) {
    if let Err(e) = app.emit("show-new-games", ()) {
        crate::applog::line(&format!("new games: could not tell the window to show the Games page: {e}"));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn names(list: &[&str]) -> BTreeSet<String> {
        list.iter().map(|n| n.to_string()).collect()
    }

    fn strings(list: &[&str]) -> Vec<String> {
        list.iter().map(|n| n.to_string()).collect()
    }

    #[test]
    fn the_first_look_knows_every_game_and_tells_of_none() {
        let known = Known::seeded(&names(&["Bully", "Prey"]), "2026-11-20");
        assert!(known.untold.is_empty() && known.unshown.is_empty());
        assert_eq!(known.first_listed.get("Prey").map(String::as_str), Some("2026-11-20"));
    }

    #[test]
    fn a_game_listed_for_the_first_time_is_new_to_both_the_tray_and_the_games_page() {
        let mut known = Known::seeded(&names(&["Bully"]), "2026-11-20");
        assert_eq!(known.add(&names(&["Bully", "Prey"]), "2026-11-25"), strings(&["Prey"]));
        assert_eq!(known.untold, names(&["Prey"]));
        assert_eq!(known.unshown, names(&["Prey"]));
        assert_eq!(known.first_listed.get("Prey").map(String::as_str), Some("2026-11-25"));
        assert_eq!(known.first_listed.get("Bully").map(String::as_str), Some("2026-11-20"));
        assert!(known.add(&names(&["Bully", "Prey"]), "2026-11-26").is_empty(), "a game is new once");
    }

    #[test]
    fn a_game_that_goes_and_comes_back_is_not_new_again() {
        let mut known = Known::seeded(&names(&["Bully", "Prey"]), "2026-11-20");
        assert!(known.add(&names(&["Bully"]), "2026-11-21").is_empty());
        assert!(known.add(&names(&["Bully", "Prey"]), "2026-11-22").is_empty());
    }

    #[test]
    fn told_leaves_the_games_page_to_show_them_and_dismissing_there_settles_both() {
        let mut known = Known::seeded(&names(&[]), "2026-11-20");
        known.add(&names(&["Prey", "Bully"]), "2026-11-25");
        known.told(&strings(&["Prey"]));
        assert_eq!(known.untold, names(&["Bully"]));
        assert_eq!(known.unshown, names(&["Bully", "Prey"]));
        known.shown(&strings(&["Bully", "Prey"]));
        assert!(known.untold.is_empty() && known.unshown.is_empty());
    }

    #[test]
    fn only_released_games_count_and_a_game_two_backends_list_is_one() {
        use headstart_core::catalog::CatalogGame;
        let game = |name: &str| CatalogGame { name: name.into(), ..CatalogGame::default() };
        let backend = |name: &str, games: Vec<CatalogGame>| CatalogBackend { name: name.into(), label: name.into(), games, others: Vec::new() };
        let catalog = vec![
            backend(
                "unreal",
                vec![
                    game("Prey"),
                    CatalogGame { prerelease: Some("the aim is off".into()), ..game("Parked") },
                    CatalogGame { dev_build: true, ..game("Pkg") },
                ],
            ),
            backend("unreal-x86", vec![game("Prey")]),
        ];
        assert_eq!(released(catalog, true), names(&["Prey"]));
    }

    #[test]
    fn a_game_that_takes_the_plugin_is_new_only_on_windows() {
        use headstart_core::catalog::CatalogGame;
        let game = CatalogGame { name: "Truck".into(), ..CatalogGame::default() };
        let catalog = vec![CatalogBackend { name: headstart_core::scs::BACKEND.into(), label: "P".into(), games: vec![game], others: Vec::new() }];
        assert_eq!(released(catalog.clone(), true), names(&["Truck"]));
        assert!(released(catalog, false).is_empty());
    }

    #[test]
    fn the_file_reads_back_as_written_and_refuses_what_does_not_add_up() {
        let mut known = Known::seeded(&names(&["Bully", "Tom Clancy's \"Ghost\" Recon"]), "2026-11-20");
        known.add(&names(&["Prey"]), "2026-11-25");
        assert_eq!(Known::parse(&known.text()).unwrap(), known);
        let e = Known::parse("version = 1\nuntold = [\"Prey\"]\nunshown = []\n[first_listed]\n").unwrap_err();
        assert!(e.contains("untold names \"Prey\""), "{e}");
        let e = Known::parse("version = 1\nuntold = []\nunshown = []\n[first_listed]\nPrey = \"25/11/2026\"\n").unwrap_err();
        assert!(e.contains("not YYYY-MM-DD"), "{e}");
        let e = Known::parse("version = 2\nuntold = []\nunshown = []\n[first_listed]\n").unwrap_err();
        assert!(e.contains("version 1"), "{e}");
    }

    #[test]
    fn a_missing_file_is_written_by_the_first_change_and_an_unreadable_one_is_never_written_over() {
        let dir = std::env::temp_dir().join(format!("headstart-new-games-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join(FILE_NAME);
        let store = NewGames::new(path.clone());
        assert!(store.read_with(|k| k.is_none()).unwrap());
        store.change(|_| Ok((Known::seeded(&names(&["Bully"]), "2026-11-20"), ()))).unwrap();
        assert!(Known::parse(&std::fs::read_to_string(&path).unwrap()).unwrap().first_listed.contains_key("Bully"));

        std::fs::write(&path, "not toml [").unwrap();
        let store = NewGames::new(path.clone());
        assert!(store.read_with(|_| ()).is_err());
        assert!(store.change(|_| Ok((Known::seeded(&names(&[]), "2026-11-20"), ()))).is_err());
        assert_eq!(std::fs::read_to_string(&path).unwrap(), "not toml [");
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn the_notification_gives_both_counts() {
        let notice = |total, installed| {
            let (title, text) = notice(total, installed);
            (title.to_string(), text.to_string())
        };
        assert_eq!(notice(10, 3).0, "Head tracking in 10 new games, 3 of them yours");
        assert_eq!(notice(10, 0).0, "Head tracking is available in 10 new games");
        assert_eq!(notice(1, 0).0, "Head tracking is available in 1 new game");
        assert_eq!(notice(4, 4).0, "Head tracking is available in 4 of your games");
        assert_eq!(notice(1, 1).0, "Head tracking is available in 1 of your games");
        assert_eq!(notice(1, 1).1, "Click to see it in HeadStart.");
        assert_eq!(notice(2, 1).1, "Click to see them in HeadStart.");
    }

    #[test]
    fn new_games_wait_for_a_game_to_close_and_go_to_the_page_only_when_the_window_is_in_front() {
        assert_eq!(tell(0, false, false), Tell::Nobody);
        assert_eq!(tell(0, true, true), Tell::Nobody);
        assert_eq!(tell(3, true, false), Tell::Later);
        assert_eq!(tell(3, true, true), Tell::Later);
        assert_eq!(tell(3, false, true), Tell::Page);
        assert_eq!(tell(3, false, false), Tell::Tray);
    }

    #[test]
    fn installed_counts_by_the_name_after_the_backend_even_one_with_a_slash() {
        let on_disk = strings(&["unreal/Prey", "source/Half-Life 2: Episode One/Two", "unity/Bully"]);
        assert_eq!(installed(&strings(&["Prey", "Half-Life 2: Episode One/Two", "Thief"]), &on_disk), 2);
        assert_eq!(installed(&strings(&["Thief"]), &on_disk), 0);
    }

    #[test]
    fn today_reads_as_a_day() {
        assert!(is_day(&today()), "{}", today());
    }
}
