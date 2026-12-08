// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The stores on Linux: Steam, whose Proton runs the Windows games Headstart loads into. Its
//! client keeps the same files as on Windows, under the home folder; other stores' games
//! (Heroic, Lutris, Bottles) are found when they run, not listed here.

use std::collections::{BTreeMap, BTreeSet};
use std::path::PathBuf;
use std::process::{Command, Stdio};

use super::steam::{steam_apps_in, steam_installs_in, SteamApp};
use super::{Clients, Installs, Launch, Store};
use crate::Error;

/// Where the Steam client is installed: the first of the places Steam's packages put it that
/// holds its library list. None without Steam.
pub fn steam_root() -> Result<Option<PathBuf>, String> {
    let Some(home) = dirs::home_dir() else { return Ok(None) };
    let data = dirs::data_dir().unwrap_or_else(|| home.join(".local/share"));
    let candidates = [
        // A link Steam keeps to wherever it is installed.
        home.join(".steam/steam"),
        home.join(".steam/root"),
        data.join("Steam"),
        home.join(".steam/debian-installation"),
        // Flatpak and Snap; their games' Wine sessions are in sandboxes of their own.
        home.join(".var/app/com.valvesoftware.Steam/.local/share/Steam"),
        home.join("snap/steam/common/.local/share/Steam"),
    ];
    Ok(candidates
        .iter()
        .find(|c| c.join("steamapps/libraryfolders.vdf").is_file())
        .map(|c| std::fs::canonicalize(c).unwrap_or_else(|_| c.clone())))
}

/// Every game Steam has fully installed, in every library on an attached drive. Steam's own
/// tools (Proton, the runtimes, the redistributables) are installed as apps too, and listed.
pub fn steam_apps() -> Result<Vec<SteamApp>, String> {
    steam_apps_in(steam_root()?.as_deref())
}

/// Reads Steam's install records; the other stores keep none Headstart reads on Linux.
pub fn scan() -> Installs {
    let mut out = Installs::default();
    match steam_root().and_then(|root| steam_installs_in(root.as_deref())) {
        Ok(s) => out.steam = s,
        Err(e) => out.problems.push(format!("Steam: {e}")),
    }
    out
}

/// Which stores Headstart can hand a launch to: Steam, when its client is installed.
pub fn clients() -> Result<Clients, String> {
    Ok(Clients { steam: steam_command().is_some(), epic: false, gog: false, microsoft: false, ubisoft: false })
}

/// GOG Galaxy does not run on Linux, so nothing is owned through it.
pub fn galaxy_owned() -> Result<BTreeSet<String>, String> {
    Ok(BTreeSet::new())
}

/// The Microsoft Store does not run on Linux.
pub fn microsoft_families() -> Result<BTreeMap<String, String>, String> {
    Ok(BTreeMap::new())
}

/// GOG's pages are offered only for a game GOG Galaxy can start, which Linux has not.
pub fn gog_page(id: u64) -> Result<String, String> {
    Err(format!("GOG product {id}: GOG Galaxy does not run on Linux"))
}

/// The steam command: the one on PATH, else the client's own launcher script.
fn steam_command() -> Option<PathBuf> {
    let on_path = std::env::var_os("PATH").and_then(|path| std::env::split_paths(&path).map(|d| d.join("steam")).find(|p| p.is_file()));
    on_path.or_else(|| steam_root().ok().flatten().map(|r| r.join("steam.sh")).filter(|p| p.is_file()))
}

/// Hands the launch to its store, the way the store's own shortcut does: a steam:// address to
/// the running Steam client, which starts the game through Proton. Returns once the store has
/// it; the game itself starts after.
pub fn launch(l: &Launch) -> Result<(), Error> {
    let (program, args): (PathBuf, Vec<String>) = match l.store {
        Store::Steam => {
            let steam = steam_command().ok_or_else(|| Error::Invalid("Steam is not installed, so Headstart cannot start a Steam game".into()))?;
            (steam, vec![l.file.clone()])
        }
        other => return Err(Error::Invalid(format!("Headstart on Linux starts games through Steam only, and this one is installed from {}", other.label()))),
    };
    let mut command = Command::new(&program);
    command.args(&args).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    // The client hands the address to the Steam already running and exits; it is reaped on a
    // thread of its own so it leaves no zombie behind.
    let mut child = command.spawn().map_err(|e| Error::Io { what: format!("starting {} {}", program.display(), args.join(" ")), source: e })?;
    std::thread::spawn(move || child.wait());
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_launch_from_another_store_is_refused() {
        let l = Launch { store: Store::Epic, file: "com.epicgames.launcher://apps/x".into(), args: None, root: None };
        assert!(launch(&l).unwrap_err().to_string().contains("through Steam only"));
    }

    #[test]
    fn the_steam_root_found_holds_its_library_list() {
        if let Some(root) = steam_root().unwrap() {
            assert!(root.join("steamapps/libraryfolders.vdf").is_file());
        }
    }
}
