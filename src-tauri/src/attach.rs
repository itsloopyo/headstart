// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The tray's Attach menu, which lists the running games Headstart can turn on by hand. A game
//! whose profile names PunkBuster opens the window on the warning the player must accept
//! first, every time (owner, 2026-11-05; the check is headstart_core::profiled::manual_consent).

use std::collections::BTreeMap;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use headstart_core::locale::{Language, Msg};
use headstart_core::manifest::Backends;
use headstart_core::{engine, msg};
use headstart_core::package::Catalog;
use headstart_core::process::{self, WindowedProcess};
use headstart_core::profiled::Profiled;
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};

/// What picking a game in the Attach menu does.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum How {
    /// Turns it on.
    Now,
    /// Opens Headstart's window on the game with the warning about this anti-cheat to accept.
    Warn(&'static str),
    /// Opens Headstart's window on the game's page: no profile names it, and Headstart tries it
    /// on the engine's defaults only once the player says so there.
    Page,
}

/// How a running game is turned on from the tray, or `None` when the menu does not list it:
/// no backend claims it, Headstart cannot tell which game it is yet, or Headstart never loads
/// into it (Easy Anti-Cheat or BattlEye in its profile or files, with no start without it,
/// or a game `engine::refused_game` names), or it is a pre-release game or one no profile
/// names, which this build parks (`prerelease_shown` false). `files_refusal` is `engine::anticheat_refusal` of the game's probe.
pub fn how(claimed: bool, profile: Option<&Profiled>, files_refusal: bool, prerelease_shown: bool) -> Option<How> {
    if !claimed {
        return None;
    }
    let profile = profile?;
    if headstart_core::profiled::parked(profile, prerelease_shown).is_some() {
        return None;
    }
    match profile {
        Profiled::Pending { .. } => None,
        Profiled::Untested => (!files_refusal).then_some(How::Page),
        Profiled::Named { refused_anticheat, starts_without_anticheat, manual_anticheat, .. } => {
            if (refused_anticheat.is_some() || files_refusal) && !starts_without_anticheat {
                return None;
            }
            Some(manual_anticheat.map_or(How::Now, How::Warn))
        }
    }
}

/// One line of the Attach menu.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Item {
    pub pid: u32,
    pub label: String,
    /// Headstart's backend is loaded in it.
    pub on: bool,
}

/// The profile's name for a game, else its window title, else its executable.
fn name_of(w: &WindowedProcess, profile: Option<&Profiled>) -> String {
    match profile {
        Some(Profiled::Named { game, .. }) => game.clone(),
        _ if !w.title.trim().is_empty() => w.title.trim().to_string(),
        _ => w.name.clone(),
    }
}

/// The menu's words in `lang` for the game `name`; one that needs the warning or its page says so.
pub fn label(name: &str, how: &How, lang: &Language) -> String {
    match how {
        How::Now => name.to_string(),
        How::Warn(ac) => format!("{name} ({ac})"),
        How::Page => msg!("tray.no_profile", name = name).said(lang),
    }
}

/// What one running process was found to be, kept while it runs.
struct Seen {
    /// Its executable name, so a process id passed to another program is looked at again.
    name: String,
    /// The backend DLL, the game's name and what picking it does, when the menu lists it.
    listed: Option<(PathBuf, String, How)>,
    /// When it was looked at. A game not listed is looked at again after `LOOK_AGAIN`,
    /// since its engine or mod can show only after its window appears.
    at: Instant,
}

const LOOK_AGAIN: Duration = Duration::from_secs(15);

/// The running games the Attach menu lists, each looked at once.
#[derive(Default)]
pub struct Lister {
    seen: BTreeMap<u32, Seen>,
}

impl Lister {
    /// The menu's lines now in `lang`, sorted by label. A game that cannot be read is left out.
    pub fn items(&mut self, backends: &Backends, catalog: Option<&Catalog>, lang: &Language) -> Result<Vec<Item>, String> {
        let windowed = process::list_windowed().map_err(|e| e.to_string())?;
        self.seen.retain(|pid, s| windowed.iter().any(|w| w.pid == *pid && w.name == s.name));
        let mut items = Vec::new();
        for w in &windowed {
            let fresh = self.seen.get(&w.pid).is_some_and(|s| s.listed.is_some() || s.at.elapsed() < LOOK_AGAIN);
            if !fresh {
                let listed = match look(backends, catalog, w) {
                    Ok(listed) => listed,
                    Err(e) => {
                        // The page shows the same reason under Running games.
                        eprintln!("headstart: the tray's Attach menu leaves out process {} ({}): {e}", w.pid, w.name);
                        None
                    }
                };
                self.seen.insert(w.pid, Seen { name: w.name.clone(), listed, at: Instant::now() });
            }
            let Some((dll, name, how)) = &self.seen[&w.pid].listed else { continue };
            // A game that closed since the window list was read is simply left out.
            let Ok(on) = headstart_core::inject::is_loaded(w.pid, dll) else { continue };
            items.push(Item { pid: w.pid, label: label(name, how, lang), on });
        }
        items.sort_by_cached_key(|i| (i.label.to_lowercase(), i.pid));
        Ok(items)
    }
}

/// The backend DLL, the name and what picking it does for `w`, when the menu lists it.
fn look(backends: &Backends, catalog: Option<&Catalog>, w: &WindowedProcess) -> Result<Option<(PathBuf, String, How)>, String> {
    let probe = process::probe(w.pid).map_err(|e| e.to_string())?;
    let (id, _) = backends.identify_packaged(&probe, &process::Live(w.pid), catalog).map_err(|e| e.to_string())?;
    let Some(how) = how(id.dll.is_some(), id.info.profile.as_ref(), engine::anticheat_refusal(&probe).is_some(), crate::PRERELEASE_SHOWN) else {
        return Ok(None);
    };
    let name = name_of(w, id.info.profile.as_ref());
    Ok(id.dll.map(|dll| (dll, name, how)))
}

/// What the window is told when the tray opens it on a game.
#[derive(Debug, Clone, Serialize)]
pub struct TrayAttach {
    pub pid: u32,
    /// The game's name: its profile's, else its executable's. Empty when the pick failed before
    /// the game could be probed, most often because it has closed.
    pub name: String,
    /// The anti-cheat whose warning the player is asked to accept.
    pub warn: Option<&'static str>,
    /// Why Headstart could not turn it on, shown on its page.
    pub error: Option<Msg>,
}

/// The Attach menu's pick. Runs off the main thread with no App lock held: it probes the
/// game afresh, loads into it or opens the window on it. A load that fails shows why on
/// the game's page.
pub fn picked(app: &AppHandle, pid: u32) {
    let mut name = String::new();
    let looked = (|| -> Result<How, Msg> {
        let backends = crate::games::backends(app)?;
        let probe = process::probe(pid).map_err(|e| e.to_string())?;
        name = probe.executable_name.clone();
        let catalog = app.state::<crate::packages::Packages>().catalog();
        let (id, _) = backends.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
        if let Some(Profiled::Named { game, .. }) = &id.info.profile {
            name = game.clone();
        }
        how(id.dll.is_some(), id.info.profile.as_ref(), engine::anticheat_refusal(&probe).is_some(), crate::PRERELEASE_SHOWN)
            .ok_or_else(|| msg!("enable.cannot"))
    })();
    let pick = match looked {
        Ok(How::Now) => match crate::enable::enable_by_hand(app, pid, false, false) {
            Ok(crate::enable::Turned::On { .. }) => return,
            // Headstart's window would take the focus from the warning about online play.
            Ok(crate::enable::Turned::Waiting(_)) if app.state::<crate::App>().online.lock().asking(pid) => return,
            // Its page says the package downloads.
            Ok(crate::enable::Turned::Waiting(_)) => TrayAttach { pid, name, warn: None, error: None },
            Err(e) => TrayAttach { pid, name, warn: None, error: Some(e) },
        },
        Ok(How::Warn(ac)) => TrayAttach { pid, name, warn: Some(ac), error: None },
        Ok(How::Page) => TrayAttach { pid, name, warn: None, error: None },
        Err(e) => TrayAttach { pid, name, warn: None, error: Some(e) },
    };
    crate::tray::show(app);
    app.emit("tray-attach", pick).expect("emitting tray-attach");
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn named(manual: Option<&'static str>, refused: Option<&'static str>, start: bool) -> Profiled {
        Profiled::Named {
            game: "F.E.A.R.".into(),
            path: PathBuf::new(),
            refused_anticheat: refused,
            manual_anticheat: manual,
            starts_without_anticheat: start,
            prerelease: None,
            online_warning: None,
        }
    }

    #[test]
    fn the_menu_lists_every_game_headstart_can_turn_on_and_says_how() {
        assert_eq!(how(true, Some(&named(None, None, false)), false, false), Some(How::Now));
        assert_eq!(how(true, Some(&named(Some("PunkBuster"), None, false)), false, false), Some(How::Warn("PunkBuster")));
        // A game no profile names, only from its page in a development build.
        assert_eq!(how(true, Some(&Profiled::Untested), false, true), Some(How::Page));
        assert_eq!(how(true, Some(&Profiled::Untested), false, false), None);
        // Not a game, not known yet, or one Headstart never loads into.
        assert_eq!(how(false, None, false, false), None);
        assert_eq!(how(true, Some(&Profiled::Pending { reason: "r".into() }), false, false), None);
        assert_eq!(how(true, Some(&named(None, Some("BattlEye"), false)), false, false), None);
        assert_eq!(how(true, Some(&named(None, None, false)), true, false), None);
        assert_eq!(how(true, Some(&Profiled::Untested), true, true), None);
        // One whose profile names a start without its anti-cheat: the load checks Play started it.
        assert_eq!(how(true, Some(&named(None, Some("Easy Anti-Cheat"), true)), true, false), Some(How::Now));
        // A pre-release game, only in a build that shows them.
        let pre = Profiled::Named {
            game: "F.E.A.R.".into(),
            path: PathBuf::new(),
            refused_anticheat: None,
            manual_anticheat: None,
            starts_without_anticheat: false,
            prerelease: Some("the gun swings".into()),
            online_warning: None,
        };
        assert_eq!(how(true, Some(&pre), false, false), None);
        assert_eq!(how(true, Some(&pre), false, true), Some(How::Now));
    }

    #[test]
    fn the_menu_names_a_game_by_its_profile_and_says_when_it_asks_first() {
        let w = WindowedProcess { pid: 7, name: "FEAR.exe".into(), title: " F.E.A.R. v1.08 ".into(), exe_path: None };
        assert_eq!(name_of(&w, Some(&named(None, None, false))), "F.E.A.R.");
        assert_eq!(name_of(&w, Some(&Profiled::Untested)), "F.E.A.R. v1.08");
        let untitled = WindowedProcess { title: "  ".into(), ..w };
        assert_eq!(name_of(&untitled, Some(&Profiled::Untested)), "FEAR.exe");
        let english = headstart_core::locale::english();
        assert_eq!(label("F.E.A.R.", &How::Warn("PunkBuster"), english), "F.E.A.R. (PunkBuster)");
        assert_eq!(label("F.E.A.R.", &How::Now, english), "F.E.A.R.");
        assert_eq!(label("FEAR.exe", &How::Page, english), "FEAR.exe (no profile)");
    }
}
