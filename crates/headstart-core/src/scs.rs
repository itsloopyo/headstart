// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Euro Truck Simulator 2 and American Truck Simulator, which load HeadStart's plugin themselves
//! (native/prism3d/src/plugin.cpp) through the SDK SCS Software publishes. Setting a game up puts
//! the plugin's DLL in the game's `plugins` folder and adds the plugin's inputs to the head
//! tracking lines of each of the player's game profiles, in its `controls.sii`. Both are done
//! only while the game is closed: it holds the DLL open, and writes the controls files itself.

use std::path::{Path, PathBuf};

use crate::locale::Msg;
use crate::prefs::store;
use crate::{engine, msg, process};

mod controls;

/// The one backend whose games load it themselves. HeadStart never loads it into anything.
pub const BACKEND: &str = "prism3d";
const DLL: &str = "UniversalHeadTracking.Prism3D.dll";

/// Refuses to load the plugin into a game: only the game itself does that.
pub fn check_not_plugin(dll: &Path) -> Result<(), crate::Error> {
    if dll.file_name().is_some_and(|n| n.eq_ignore_ascii_case(DLL)) {
        return Err(crate::Error::Invalid(format!("{DLL} is a plugin the game loads itself, so HeadStart does not load it into a game")));
    }
    Ok(())
}

/// A game that takes the plugin.
#[derive(Debug, PartialEq, Eq)]
pub struct Game {
    pub exe: &'static str,
    /// Its folder in the player's Documents, which holds the player's game profiles.
    documents: &'static str,
}

pub const GAMES: &[Game] = &[
    Game { exe: "eurotrucks2.exe", documents: "Euro Truck Simulator 2" },
    Game { exe: "amtrucks.exe", documents: "American Truck Simulator" },
];

impl Game {
    /// The game's name, which its folder in Documents has.
    pub fn name(&self) -> &'static str {
        self.documents
    }
}

/// The game its executable's file name is.
pub fn game_of(exe_name: &str) -> Option<&'static Game> {
    GAMES.iter().find(|g| g.exe.eq_ignore_ascii_case(exe_name))
}

/// The folders of Documents/<game> that hold the player's game profiles, a folder each: those on
/// this PC, and those in the Steam cloud, whose controls are kept here too.
const PROFILE_FOLDERS: &[&str] = &["profiles", "steam_profiles"];
const CONTROLS: &str = "controls.sii";
/// The controls as they were before HeadStart first changed them.
const BACKUP: &str = "controls.sii.before-headstart";

/// Where one installed game keeps what HeadStart changes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Place {
    plugins: PathBuf,
    documents: PathBuf,
}

/// What setting a game up came to.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Done {
    /// The game profiles whose controls hold HeadStart's lines now. None before the player has
    /// made a profile in the game.
    pub profiles: usize,
    /// The controls files HeadStart could not add itself to, and why.
    pub skipped: Vec<(PathBuf, String)>,
}

impl Place {
    /// `root` is the folder the store installed the game in, `documents` the player's Documents.
    pub fn new(root: &Path, game: &Game, documents: &Path) -> Place {
        Place { plugins: root.join("bin").join("win_x64").join("plugins"), documents: documents.join(game.documents) }
    }

    fn plugin(&self, dll: &Path) -> PathBuf {
        self.plugins.join(dll.file_name().expect("a backend's DLL path names a file"))
    }

    /// Whether the player set the game up: the plugin is in the game's folder.
    pub fn is_set_up(&self, dll: &Path) -> Result<bool, Msg> {
        self.plugin(dll).try_exists().map_err(|e| format!("looking for {}: {e}", self.plugin(dll).display()).into())
    }

    /// Every game profile's controls file.
    fn controls(&self) -> Result<Vec<PathBuf>, Msg> {
        let mut found = Vec::new();
        for folder in PROFILE_FOLDERS {
            let dir = self.documents.join(folder);
            let listed = match std::fs::read_dir(&dir) {
                Ok(l) => l,
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => continue,
                Err(e) => return Err(format!("listing {}: {e}", dir.display()).into()),
            };
            for profile in listed {
                let file = profile.map_err(|e| format!("listing {}: {e}", dir.display()))?.path().join(CONTROLS);
                if file.is_file() {
                    found.push(file);
                }
            }
        }
        found.sort();
        Ok(found)
    }

    /// The controls files HeadStart's lines cannot be put in.
    pub fn not_understood(&self) -> Result<Vec<PathBuf>, Msg> {
        let bad = |f: &PathBuf| !std::fs::read_to_string(f).is_ok_and(|t| controls::with_headstart(&t).is_ok());
        Ok(self.controls()?.into_iter().filter(bad).collect())
    }

    /// Puts the plugin at `dll` in the game and HeadStart's lines in every game profile's
    /// controls. Doing it again brings both up to date, and touches no file that already is. A
    /// controls file that cannot be changed is left as it was and named, and the others go on.
    pub fn set_up(&self, dll: &Path) -> Result<Done, Msg> {
        let files = self.controls()?;
        std::fs::create_dir_all(&self.plugins).map_err(|e| format!("making {}: {e}", self.plugins.display()))?;
        let bytes = std::fs::read(dll).map_err(|e| format!("reading {}: {e}", dll.display()))?;
        let to = self.plugin(dll);
        let now = store::read(&to).map_err(|e| e.to_string())?;
        if now.as_deref() != Some(&bytes) {
            store::write_checked(&to, now.as_deref(), &bytes).map_err(|e| e.to_string())?;
        }
        let mut done = Done::default();
        for file in files {
            match add_to(&file) {
                Ok(()) => done.profiles += 1,
                Err(why) => done.skipped.push((file, why)),
            }
        }
        Ok(done)
    }

    /// Takes HeadStart's lines out of every controls file, which leaves whatever else the player
    /// changed since, then the plugin out of the game. The plugin stays, and with it the way to
    /// try again, while a file still holds HeadStart's lines.
    pub fn take_out(&self, dll: &Path) -> Result<(), Msg> {
        let mut kept = None;
        for file in self.controls()? {
            if let Err(why) = take_from(&file) {
                kept.get_or_insert((file, why));
            }
        }
        if let Some((file, why)) = kept {
            return Err(msg!("plugin.controls_left", file = file.display().to_string()).because(why));
        }
        let plugin = self.plugin(dll);
        if plugin.is_file() {
            std::fs::remove_file(&plugin).map_err(|e| format!("deleting {}: {e}", plugin.display()))?;
        }
        // Only an empty folder goes: another plugin keeps it.
        let empty = std::fs::read_dir(&self.plugins).is_ok_and(|mut l| l.next().is_none());
        if empty {
            std::fs::remove_dir(&self.plugins).map_err(|e| format!("deleting {}: {e}", self.plugins.display()))?;
        }
        Ok(())
    }
}

fn add_to(file: &Path) -> Result<(), String> {
    let before = std::fs::read_to_string(file).map_err(|e| e.to_string())?;
    let after = controls::with_headstart(&before)?;
    if after == before {
        return Ok(());
    }
    let backup = file.with_file_name(BACKUP);
    if !backup.exists() {
        store::write_checked(&backup, None, before.as_bytes()).map_err(|e| e.to_string())?;
    }
    store::write_checked(file, Some(before.as_bytes()), after.as_bytes()).map_err(|e| e.to_string())
}

fn take_from(file: &Path) -> Result<(), String> {
    let bytes = std::fs::read(file).map_err(|e| e.to_string())?;
    if controls::names_headstart(&bytes) {
        let before = std::str::from_utf8(&bytes).map_err(|e| e.to_string())?;
        let after = controls::without_headstart(before)?;
        store::write_checked(file, Some(&bytes), after.as_bytes()).map_err(|e| e.to_string())?;
    }
    let backup = file.with_file_name(BACKUP);
    if backup.is_file() {
        std::fs::remove_file(&backup).map_err(|e| format!("deleting {}: {e}", backup.display()))?;
    }
    Ok(())
}

/// The running copies of the games that take the plugin.
pub fn running() -> Result<Vec<(u32, &'static Game)>, crate::Error> {
    Ok(process::list_all()?.into_iter().filter_map(|(pid, name)| Some((pid, game_of(&name)?))).collect())
}

/// Where a running game stands with the plugin.
#[derive(Debug, PartialEq, Eq)]
pub enum Plugin {
    In,
    Out,
    /// TruckersMP is running in the game, and why that matters.
    Refused(Msg),
}

pub fn plugin_in(pid: u32) -> Result<Plugin, crate::Error> {
    Ok(plugin_among(&process::module_names(pid)?))
}

fn plugin_among(modules: &[String]) -> Plugin {
    if engine::truckersmp_in(modules) {
        Plugin::Refused(msg!("guard.refused.truckersmp"))
    } else if modules.iter().any(|m| process::is_backend(m)) {
        Plugin::In
    } else {
        Plugin::Out
    }
}

/// Whether the plugin is in the plugins folder beside a game's executable.
pub fn is_beside(exe: &Path, dll: &Path) -> Result<bool, Msg> {
    let plugin = exe.with_file_name("plugins").join(dll.file_name().expect("a backend's DLL path names a file"));
    plugin.try_exists().map_err(|e| format!("looking for {}: {e}", plugin.display()).into())
}

#[cfg(test)]
mod tests;
