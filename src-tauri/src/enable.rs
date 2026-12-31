// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Turning head tracking on in a running game by hand: which backend DLL may load into it,
//! and what keeps Headstart out of it.

use std::path::PathBuf;

use headstart_core::locale::Msg;
use headstart_core::profiled::Profiled;
use headstart_core::{backend, engine, msg, process};
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::games::backends;
use crate::packages::Packages;
use crate::relays::{load_backend, Load};
use crate::{oldmods, App, PRERELEASE_SHOWN};

/// Why Headstart will not load into the game in `probe` for anti-cheat, or `None` when it
/// may as far as anti-cheat goes. A game whose files or profile show Easy Anti-Cheat or
/// BattlEye is loaded into only when its profile names how it starts without it, Play
/// started it that way and nothing of it runs now (`started`, from
/// `App::started_without_anticheat`).
fn anticheat_refusal(probe: &engine::Probe, profile: &Profiled, started: Option<Result<(), Msg>>) -> Option<Msg> {
    let by_profile = match profile {
        Profiled::Named { refused_anticheat: Some(ac), .. } => Some(headstart_core::profiled::refused_by_profile(ac)),
        _ => None,
    };
    let refusal = by_profile.or_else(|| engine::anticheat_refusal(probe))?;
    match (profile, started) {
        (Profiled::Named { starts_without_anticheat: true, .. }, Some(Ok(()))) => {
            // A module list or bootstrapper ini that did not read is still a reason: what is loaded or started is unknown.
            engine::unchecked_for_anticheat(probe)
        }
        (Profiled::Named { starts_without_anticheat: true, .. }, Some(Err(why))) => Some(why),
        (Profiled::Named { starts_without_anticheat: true, .. }, None) => Some(msg!("enable.start_with_play")),
        _ => Some(refusal),
    }
}

/// What to say of a game Windows does not let HeadStart look into: why its anti-cheat keeps
/// HeadStart out, or `None` for a game with no Easy Anti-Cheat or BattlEye in its files or profile.
pub(crate) fn closed_by(probe: &engine::Probe, profile: Option<&Profiled>, started: Option<Result<(), Msg>>) -> Option<Msg> {
    let named = matches!(profile, Some(Profiled::Named { refused_anticheat: Some(_), .. }));
    if !named && engine::anticheat(probe).is_none() {
        return None;
    }
    anticheat_refusal(probe, profile.unwrap_or(&Profiled::Untested), started)
}

/// `closed_by` of the game running in `pid`.
pub fn closed_by_anticheat(app: &AppHandle, pid: u32) -> Result<Option<Msg>, String> {
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends(app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    Ok(closed_by(&probe, id.info.profile.as_ref(), app.state::<App>().started_without_anticheat(pid)))
}

/// The DLL to load into the game in `pid`. A game `engine::refused_game` names is never
/// loaded into, whatever claims it. A pre-release game, and a game no profile names, is
/// loaded into only by a development build (`profiled::parked`); a game no profile names
/// then only when the user has said to try it, and never when it ships anti-cheat; one whose
/// profile names Easy Anti-Cheat or BattlEye, or whose files show either, only as
/// `anticheat_refusal` allows; one whose profile names PunkBuster only when the player
/// accepted the warning for this load (`accepted_warning`, `profiled::manual_consent`).
fn dll_to_enable(app: &AppHandle, pid: u32, try_untested: bool, accepted_warning: bool) -> Result<PathBuf, Msg> {
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    if let Some(why) = engine::refused_game(&probe) {
        return Err(why);
    }
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends(app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    let dll = id.dll.ok_or_else(|| msg!("enable.no_backend", engine = &id.info.label))?;
    if let Some(why) = oldmods::refusal(&process::exe_path(pid).map_err(|e| e.to_string())?) {
        return Err(why);
    }
    let profile = id.info.profile.expect("a claimed game has a profile answer");
    if let Some(why) = headstart_core::profiled::parked(&profile, PRERELEASE_SHOWN) {
        return Err(why);
    }
    match profile {
        Profiled::Named { .. } => {
            let started = app.state::<App>().started_without_anticheat(pid);
            if let Some(why) = anticheat_refusal(&probe, &profile, started) {
                return Err(why);
            }
            headstart_core::profiled::manual_consent(&profile, accepted_warning)?;
        }
        Profiled::Pending { reason } => return Err(msg!("enable.pending", why = reason)),
        Profiled::Untested => {
            if let Some(ac) = engine::anticheat(&probe) {
                return Err(msg!("enable.untested_anticheat", anticheat = ac));
            }
            if let Some(why) = engine::anticheat_refusal(&probe) {
                return Err(why);
            }
            if !try_untested {
                return Err(msg!("enable.untested_confirm"));
            }
        }
    }
    Ok(dll)
}

#[derive(Serialize)]
pub struct Enabled {
    pid: u32,
    /// The port and log of the backend now on; none while it waits (`waiting`).
    relay_port: Option<u16>,
    log: Option<PathBuf>,
    /// Why it is not on yet: its package downloads, or the player has the online warning to
    /// answer, and it is turned on once that is done.
    waiting: Option<Msg>,
}

/// Lets the Flatpak app the game in `pid` runs in see HeadStart's folders, from its next start.
#[cfg(target_os = "linux")]
#[tauri::command]
pub async fn allow_flatpak(app: AppHandle, pid: u32) -> Result<(), Msg> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let allowed = headstart_core::sandbox::allow(pid)?;
        crate::applog::line(&format!("the Flatpak app {allowed} may see HeadStart's folders from its next start"));
        Ok(())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(not(target_os = "linux"))]
#[tauri::command]
pub async fn allow_flatpak(pid: u32) -> Result<(), Msg> {
    Err(format!("process {pid} runs in no Flatpak app").into())
}

/// Turns head tracking on by hand. `accepted_warning`: the player accepted the warning
/// Headstart shows before it loads into a game with PunkBuster, for this load.
#[tauri::command]
pub async fn enable_game(app: AppHandle, pid: u32, try_untested: bool, accepted_warning: bool) -> Result<Enabled, Msg> {
    app.state::<App>().ready()?;
    let turned = {
        let app = app.clone();
        tauri::async_runtime::spawn_blocking(move || enable_by_hand(&app, pid, try_untested, accepted_warning))
            .await
            .map_err(|e| e.to_string())??
    };
    match turned {
        Turned::On { dll, port } => {
            let log = backend::log_path(&dll, &process::exe_path(pid).map_err(|e| e.to_string())?, pid).map_err(|e| e.to_string())?;
            Ok(Enabled { pid, relay_port: Some(port), log: Some(log), waiting: None })
        }
        Turned::Waiting(why) => Ok(Enabled { pid, relay_port: None, log: None, waiting: Some(why) }),
    }
}

/// What came of turning a game on by hand.
pub enum Turned {
    /// The backend at `dll` is in, listening on `port`.
    On { dll: PathBuf, port: u16 },
    /// Its package downloads, or the online warning is up, and the game is turned on once the
    /// package is in or the player clicks OK; why, as its page says.
    Waiting(Msg),
}

/// Loads the backend into the game in `pid` by hand, as `dll_to_enable` allows. What Auto head tracking
/// said of the game no longer applies once it is on.
pub fn enable_by_hand(app: &AppHandle, pid: u32, try_untested: bool, accepted_warning: bool) -> Result<Turned, Msg> {
    let dll = dll_to_enable(app, pid, try_untested, accepted_warning)?;
    let port = match load_backend(app, &dll, pid, Some((try_untested, accepted_warning)))? {
        Load::On(port) => port,
        Load::Waiting(why) => return Ok(Turned::Waiting(why)),
    };
    app.state::<App>().auto_done.lock().insert(pid, None);
    Ok(Turned::On { dll, port })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn named(refused: Option<&'static str>, starts_without_anticheat: bool) -> Profiled {
        Profiled::Named {
            game: "Halo".into(),
            path: PathBuf::new(),
            refused_anticheat: refused,
            manual_anticheat: None,
            starts_without_anticheat,
            seated: false,
            prerelease: None,
            online_warning: None,
        }
    }

    #[test]
    fn a_game_closed_to_headstart_is_told_apart_by_its_anticheat() {
        let plain = engine::Probe { access_denied: true, module_read_error: Some("Access is denied.".into()), ..Default::default() };
        let eac = engine::Probe { sibling_names: vec!["EasyAntiCheat".into()], ..plain.clone() };
        let key = |m: Option<Msg>| m.map(|m| m.to_string());
        // One that runs as administrator, with no anti-cheat of its own, keeps its error.
        assert_eq!(closed_by(&plain, Some(&named(None, false)), None), None);
        assert_eq!(closed_by(&plain, None, None), None);
        assert_eq!(key(closed_by(&eac, Some(&named(None, false)), None)), Some(msg!("guard.ships", anticheat = "Easy Anti-Cheat").to_string()));
        assert_eq!(key(closed_by(&eac, None, None)), Some(msg!("guard.ships", anticheat = "Easy Anti-Cheat").to_string()));
        assert_eq!(
            key(closed_by(&plain, Some(&named(Some("BattlEye"), false)), None)),
            Some(headstart_core::profiled::refused_by_profile("BattlEye").to_string())
        );
        assert_eq!(key(closed_by(&eac, Some(&named(Some("Easy Anti-Cheat"), true)), None)), Some(msg!("enable.start_with_play").to_string()));
    }
}
