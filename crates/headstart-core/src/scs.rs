// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Euro Truck Simulator 2 and American Truck Simulator, which load HeadStart's plugin themselves
//! (native/prism3d/src/plugin.cpp) through the SDK SCS Software publishes. Setting a game up puts
//! the plugin's DLL in the game's `plugins` folder and adds the plugin's inputs to the head
//! tracking lines of each of the player's game profiles, in its controls file. Both are done
//! while the game is closed, or as it starts, before it has taken up a game profile
//! (`Place::profile_taken_up`): only then does it read the controls and load its plugins. Later
//! it holds the DLL open, and writes the controls files itself.
//!
//! TruckersMP starts the same game, loads the same folder and can ban for tools, so the DLL is
//! what has to be gone: it is moved aside once the game has it, and taken out before the lines,
//! which do nothing without it.
//!
//! On Linux the games run as their Windows version, through Proton, or as their own Linux version,
//! which loads the same plugin built as a Linux library (native/linux) from a folder of its own.

use std::path::{Path, PathBuf};
use std::time::Duration;

use crate::locale::Msg;
use crate::prefs::store;
use crate::{engine, msg, process};

mod controls;

/// The one backend whose games load it themselves. HeadStart never loads it into anything.
pub const BACKEND: &str = "prism3d";
pub(crate) const DLL: &str = "UniversalHeadTracking.Prism3D.dll";
/// The plugin the games' own Linux version loads, beside the DLL.
const LIBRARY: &str = "UniversalHeadTracking.Prism3D.so";
/// What the plugin is called once the game has loaded it. The game loads only `*.dll`, or `*.so`,
/// and Windows lets a loaded DLL be renamed but not deleted.
pub(crate) const ASIDE: &str = "UniversalHeadTracking.Prism3D.loaded";

/// Refuses to load the plugin into a game: only the game itself does that.
pub fn check_not_plugin(dll: &Path) -> Result<(), crate::Error> {
    if dll.file_name().is_some_and(|n| n.eq_ignore_ascii_case(DLL) || n.eq_ignore_ascii_case(LIBRARY)) {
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

/// The version of a game that is installed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Build {
    Windows,
    /// The game's own Linux version.
    Linux,
}

impl Build {
    /// The plugin this version loads, of the two that come as `dll` and beside it.
    pub fn plugin(self, dll: &Path) -> PathBuf {
        match self {
            Build::Windows => dll.to_path_buf(),
            Build::Linux => dll.with_file_name(LIBRARY),
        }
    }

    /// The other version, which Steam may have had installed before.
    pub fn other(self) -> Build {
        match self {
            Build::Windows => Build::Linux,
            Build::Linux => Build::Windows,
        }
    }

    /// The file in a game profile that holds its controls. (The Linux games' executables, 1.62,
    /// name no controls.sii.)
    fn controls(self) -> &'static str {
        match self {
            Build::Windows => "controls.sii",
            Build::Linux => "controls_linux.sii",
        }
    }

    fn folder(self) -> &'static str {
        match self {
            Build::Windows => "win_x64",
            Build::Linux => "linux_x64",
        }
    }
}

/// The game its executable's file name is.
pub fn game_of(exe_name: &str) -> Option<&'static Game> {
    GAMES.iter().find(|g| g.exe.eq_ignore_ascii_case(exe_name))
}

/// The player's Documents, as a game installed in `root` has it.
#[cfg(windows)]
pub fn documents(_root: &Path, _steam: Option<u32>) -> Result<PathBuf, Msg> {
    dirs::document_dir().ok_or_else(|| "Windows gave no Documents folder".into())
}

/// The Documents of the prefix Proton keeps for Steam app `steam`, in the library `root` is in.
/// Proton makes the prefix the first time the game starts, so it may not be there yet.
#[cfg(not(windows))]
pub fn documents(root: &Path, steam: Option<u32>) -> Result<PathBuf, Msg> {
    let app = steam.ok_or_else(|| format!("the game in {} has no Steam app id", root.display()))?;
    // steamapps/common/<folder> beside steamapps/compatdata/<app>.
    let steamapps = root.parent().and_then(Path::parent).ok_or_else(|| format!("{} is not in a Steam library", root.display()))?;
    Ok(steamapps.join("compatdata").join(app.to_string()).join("pfx/drive_c/users/steamuser/Documents"))
}

/// The folder the games' own Linux version has in place of Documents: $XDG_DATA_HOME, or
/// ~/.local/share, as the Steam that starts them has it.
#[cfg(target_os = "linux")]
pub fn linux_documents() -> Result<PathBuf, Msg> {
    crate::stores::steam_data()?.ok_or_else(|| "there is no home folder".into())
}

/// The folders of Documents/<game> that hold the player's game profiles, a folder each: those on
/// this PC, and those in the Steam cloud, whose controls are kept here too.
const PROFILE_FOLDERS: &[&str] = &["profiles", "steam_profiles"];
/// What follows a controls file's name in that of its copy from before HeadStart first changed it.
const BACKUP: &str = ".before-headstart";

fn backup_of(controls: &Path) -> PathBuf {
    let mut name = controls.as_os_str().to_owned();
    name.push(BACKUP);
    name.into()
}

/// Where one installed game keeps what HeadStart changes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Place {
    plugins: PathBuf,
    documents: PathBuf,
    controls: &'static str,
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

/// Why a running game may not read the plugin: it reads a profile's controls as it loads the
/// profile, and HeadStart's lines were not in them.
#[derive(Debug, PartialEq, Eq)]
pub enum Unread {
    /// A game profile had no controls before this run. The game writes a new profile's later than
    /// it reads them.
    NoControls,
    /// The controls file HeadStart cannot add itself to.
    NotUnderstood(PathBuf),
}

impl Place {
    /// `root` is the folder the store installed the game in, `documents` the player's Documents.
    pub fn new(root: &Path, game: &Game, documents: &Path, build: Build) -> Place {
        Place { plugins: root.join("bin").join(build.folder()).join("plugins"), documents: documents.join(game.documents), controls: build.controls() }
    }

    /// The plugin where the game loads it.
    pub fn plugin(&self, dll: &Path) -> PathBuf {
        self.plugins.join(dll.file_name().expect("a backend's DLL path names a file"))
    }

    /// Whether the plugin is where the game would load it.
    pub fn is_in(&self, dll: &Path) -> Result<bool, Msg> {
        self.plugin(dll).try_exists().map_err(|e| format!("looking for {}: {e}", self.plugin(dll).display()).into())
    }

    /// Whether anything of HeadStart's is in the game or its controls.
    pub fn holds_any(&self, dll: &Path) -> Result<bool, Msg> {
        if self.is_in(dll)? || self.plugins.join(ASIDE).is_file() {
            return Ok(true);
        }
        for file in self.controls()? {
            let bytes = std::fs::read(&file).map_err(|e| format!("reading {}: {e}", file.display()))?;
            if controls::names_headstart(&bytes) {
                return Ok(true);
            }
        }
        Ok(false)
    }

    /// Moves the plugin to where nothing loads it, once the running game has.
    pub fn set_aside(&self, dll: &Path) -> Result<(), Msg> {
        let (from, to) = (self.plugin(dll), self.plugins.join(ASIDE));
        std::fs::rename(&from, &to).map_err(|e| format!("renaming {} to {ASIDE}: {e}", from.display()).into())
    }

    /// Gets the plugin to where nothing loads it: out of a closed game, aside in a running one.
    /// Moved aside before the game has loaded it, it costs that run its head tracking.
    pub fn withdraw(&self, dll: &Path, running: bool) -> Result<(), Msg> {
        match running {
            false => self.take_out(dll),
            true if self.is_in(dll)? => self.set_aside(dll),
            true => Ok(()),
        }
    }

    /// How far the running game, which started `age` ago, has come, by the log it writes: whether
    /// it has taken up a game profile, and whether it then went on to load the plugin.
    pub fn profile_taken_up(&self, age: Duration) -> Result<Option<Loaded>, Msg> {
        let log = self.documents.join("game.log.txt");
        let failed = |e: std::io::Error| Msg::from(format!("reading {}: {e}", log.display()));
        let written = match std::fs::metadata(&log).and_then(|m| m.modified()) {
            Ok(at) => at,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
            Err(e) => return Err(failed(e)),
        };
        // The game starts its log anew, so one last written before it started is the last run's.
        if written.elapsed().is_ok_and(|since| since > age.saturating_add(AGE_SLACK)) {
            return Ok(None);
        }
        let bytes = std::fs::read(&log).map_err(failed)?;
        Ok(taken_up(&String::from_utf8_lossy(&bytes)))
    }

    /// Every game profile's folder.
    fn profiles(&self) -> Result<Vec<PathBuf>, Msg> {
        let mut found = Vec::new();
        for folder in PROFILE_FOLDERS {
            let dir = self.documents.join(folder);
            let listed = match std::fs::read_dir(&dir) {
                Ok(l) => l,
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => continue,
                Err(e) => return Err(format!("listing {}: {e}", dir.display()).into()),
            };
            for profile in listed {
                let profile = profile.map_err(|e| format!("listing {}: {e}", dir.display()))?.path();
                if profile.is_dir() {
                    found.push(profile);
                }
            }
        }
        found.sort();
        Ok(found)
    }

    /// Every game profile's controls file.
    fn controls(&self) -> Result<Vec<PathBuf>, Msg> {
        Ok(self.profiles()?.into_iter().map(|p| p.join(self.controls)).filter(|f| f.is_file()).collect())
    }

    /// Looks, with the game running from Play, for a profile that does not read the plugin. Which
    /// profile the player chose is not known here.
    pub fn unread(&self) -> Result<Option<Unread>, Msg> {
        let profiles = self.profiles()?;
        let mut none = profiles.is_empty();
        for file in profiles.iter().map(|p| p.join(self.controls)) {
            let bytes = match std::fs::read(&file) {
                Ok(b) => b,
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                    none = true;
                    continue;
                }
                Err(e) => return Err(format!("reading {}: {e}", file.display()).into()),
            };
            if controls::names_headstart(&bytes) {
                continue;
            }
            if std::str::from_utf8(&bytes).map_or(true, |t| controls::with_headstart(t).is_err()) {
                return Ok(Some(Unread::NotUnderstood(file)));
            }
            none = true;
        }
        Ok(none.then_some(Unread::NoControls))
    }

    /// What setting the game up would come to now. Changes nothing.
    pub fn look(&self) -> Result<Done, Msg> {
        let mut done = Done::default();
        for file in self.controls()? {
            match std::fs::read_to_string(&file).map_err(|e| e.to_string()).and_then(|t| controls::with_headstart(&t)) {
                Ok(_) => done.profiles += 1,
                Err(why) => done.skipped.push((file, why)),
            }
        }
        Ok(done)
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

    /// Takes the plugin out of the game, then HeadStart's lines out of every controls file, which
    /// leaves whatever else the player changed since. A file that cannot be changed is named once
    /// the rest is done.
    pub fn take_out(&self, dll: &Path) -> Result<(), Msg> {
        for plugin in [self.plugin(dll), self.plugins.join(ASIDE)] {
            if plugin.is_file() {
                std::fs::remove_file(&plugin).map_err(|e| format!("deleting {}: {e}", plugin.display()))?;
            }
        }
        // Only an empty folder goes: another plugin keeps it.
        let empty = std::fs::read_dir(&self.plugins).is_ok_and(|mut l| l.next().is_none());
        if empty {
            std::fs::remove_dir(&self.plugins).map_err(|e| format!("deleting {}: {e}", self.plugins.display()))?;
        }
        let mut kept = None;
        for file in self.controls()? {
            if let Err(why) = take_from(&file) {
                kept.get_or_insert((file, why));
            }
        }
        if let Some((file, why)) = kept {
            return Err(msg!("plugin.controls_left", file = file.display().to_string()).because(why));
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
    let backup = backup_of(file);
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
    let backup = backup_of(file);
    // Beside controls the game could not read (cut short by a power cut), the backup is the
    // player's only good copy.
    let reads = || std::fs::read_to_string(file).is_ok_and(|t| controls::without_headstart(&t).is_ok());
    if backup.is_file() && reads() {
        std::fs::remove_file(&backup).map_err(|e| format!("deleting {}: {e}", backup.display()))?;
    }
    Ok(())
}

/// The running copies of the games that take the plugin.
pub fn running() -> Result<Vec<(u32, &'static Game)>, crate::Error> {
    Ok(process::list_all()?.into_iter().filter_map(|(pid, name)| Some((pid, game_of(&name)?))).collect())
}

/// Whether a game that has taken up a game profile loaded the plugin.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Loaded {
    Yes,
    NotYet,
}

/// How far off `process::age` may be.
const AGE_SLACK: Duration = Duration::from_secs(1);

/// The games (1.62) log "Set profile finished: '<name>'", then "loading '<plugin>' '<its path>'"
/// for each plugin.
fn taken_up(log: &str) -> Option<Loaded> {
    let (_, after) = log.split_once(" : Set profile finished: ")?;
    let stem = DLL.trim_end_matches(".dll");
    let loads = after.lines().any(|l| l.split_once(" : loading '").is_some_and(|(_, rest)| rest.starts_with(stem)));
    Some(if loads { Loaded::Yes } else { Loaded::NotYet })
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

/// Whether the module at `path` in a game is the plugin, moved aside since or not.
pub fn is_plugin(path: &Path) -> bool {
    path.file_name().is_some_and(|n| [DLL, LIBRARY, ASIDE].iter().any(|p| n.eq_ignore_ascii_case(p)))
}

/// Whether the plugin is in the plugins folder beside `exe`, the executable of the game in `pid`.
pub fn is_beside(pid: u32, exe: &Path, dll: &Path) -> Result<bool, Msg> {
    #[cfg(target_os = "linux")]
    let (exe, dll) = (&process::host_path(pid, exe), &process::build(pid).plugin(dll));
    #[cfg(not(target_os = "linux"))]
    let _ = pid;
    let plugin = exe.with_file_name("plugins").join(dll.file_name().expect("a backend's DLL path names a file"));
    plugin.try_exists().map_err(|e| format!("looking for {}: {e}", plugin.display()).into())
}

#[cfg(test)]
mod tests;
