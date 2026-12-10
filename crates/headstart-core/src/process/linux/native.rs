// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Java games in their own Linux builds, which run without Wine. A package's Java agent is the
//! same on every system, so Headstart loads it into one through the JVM (inject_java.rs). Such a
//! game goes by the name its Windows executable has, which is what the catalog knows it by:
//! ProjectZomboid64 is ProjectZomboid64.exe here.

use std::path::{Path, PathBuf};

use super::{proc_file, read_proc};
use crate::game_files::Known;

/// The backend a Java game counts as having loaded while it holds a package's jars open.
pub const JAVA_BACKEND: &str = "UniversalHeadTracking.Java.dll";

/// The path of a Linux Java game's executable with .exe after it, or `None` for any other process.
/// Only Steam's games are looked at, the one store Headstart starts games from on Linux.
pub fn exe(pid: u32) -> Option<PathBuf> {
    let exe = std::fs::read_link(proc_file(pid, "exe")).ok()?;
    in_steam_library(&exe).then_some(())?;
    modules(pid).iter().any(|m| m == "libjvm.so").then(|| named(&exe))
}

pub(super) fn in_steam_library(exe: &Path) -> bool {
    // An old library's folder is SteamApps, as Steam once named it.
    exe.to_string_lossy().to_lowercase().contains("/steamapps/common/") && exe.extension().is_none_or(|e| !e.eq_ignore_ascii_case("exe"))
}

fn named(exe: &Path) -> PathBuf {
    let mut name = exe.as_os_str().to_owned();
    name.push(".exe");
    name.into()
}

/// The file names of the libraries the process has loaded.
pub fn modules(pid: u32) -> Vec<String> {
    let maps = read_proc(pid, "maps").unwrap_or_default();
    let mut out: Vec<String> = String::from_utf8_lossy(&maps)
        .lines()
        .filter_map(|l| Some(l[l.find('/')?..].rsplit('/').next()?.to_string()))
        .filter(|n| n.contains(".so"))
        .collect();
    out.sort();
    out.dedup();
    out
}

/// The backend's name in the folder of the package the game has loaded, for a game that has one:
/// the JVM holds an agent's jar open.
pub fn backend(pid: u32) -> Option<PathBuf> {
    let packages = Known::from_os().ok()?.packages();
    let packages = std::fs::canonicalize(&packages).unwrap_or(packages);
    std::fs::read_dir(proc_file(pid, "fd"))
        .ok()?
        .flatten()
        .filter_map(|e| std::fs::read_link(e.path()).ok())
        .find(|p| p.starts_with(&packages) && p.extension().is_some_and(|e| e == "jar"))
        .map(|jar| jar.with_file_name(JAVA_BACKEND))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_linux_game_goes_by_its_windows_name() {
        let exe = Path::new("/home/a/.steam/steamapps/common/ProjectZomboid/projectzomboid/ProjectZomboid64");
        assert!(in_steam_library(exe));
        assert_eq!(named(exe).file_name().unwrap(), "ProjectZomboid64.exe");
        assert!(!in_steam_library(Path::new("/usr/bin/java")));
        assert!(in_steam_library(Path::new("/mnt/old/SteamApps/common/Game/game.x86_64")));
        assert!(!in_steam_library(Path::new("/mnt/old/SteamApps/common/Game/Game.EXE")));
    }

    #[test]
    fn this_test_process_is_no_java_game() {
        let pid = std::process::id();
        assert_eq!(exe(pid), None);
        assert_eq!(backend(pid), None);
        assert!(modules(pid).iter().any(|m| m.starts_with("libc.so")));
    }
}
