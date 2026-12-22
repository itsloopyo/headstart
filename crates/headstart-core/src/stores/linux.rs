// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The stores on Linux: Steam, whose Proton runs the Windows games Headstart loads into. Its
//! client keeps the same files as on Windows, under the home folder; other stores' games
//! (Heroic, Lutris, Bottles) are found when they run, not listed here.

use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

use super::steam::{steam_apps_in, steam_installs_in, SteamApp};
use super::{Clients, Installs, Launch, Store};
use crate::Error;

/// Names the Steam a debug build uses on a PC with several: deb, snap or flatpak.
const STEAM_VARIABLE: &str = "HEADSTART_STEAM";
const FLATPAK_APP: &str = "com.valvesoftware.Steam";

#[derive(Clone, Copy, Debug, PartialEq)]
enum Package {
    /// The distribution's own package, or Valve's .deb.
    Deb,
    Snap,
    Flatpak,
}

impl Package {
    fn named(name: &str) -> Result<Package, String> {
        match name {
            "deb" => Ok(Package::Deb),
            "snap" => Ok(Package::Snap),
            "flatpak" => Ok(Package::Flatpak),
            _ => Err(format!("{STEAM_VARIABLE} is deb, snap or flatpak, not {name}")),
        }
    }

    /// Where this package puts the Steam client.
    fn roots(self, home: &Path, data: &Path) -> Vec<PathBuf> {
        match self {
            Package::Deb => vec![
                // A link Steam keeps to wherever it is installed.
                home.join(".steam/steam"),
                home.join(".steam/root"),
                data.join("Steam"),
                home.join(".steam/debian-installation"),
            ],
            // Their games' Wine sessions are in sandboxes of their own.
            Package::Flatpak => vec![home.join(".var/app").join(FLATPAK_APP).join(".local/share/Steam")],
            Package::Snap => vec![home.join("snap/steam/common/.local/share/Steam")],
        }
    }
}

/// The Steam `STEAM_VARIABLE` picks. Always None in a release build.
fn picked() -> Result<Option<Package>, String> {
    if !cfg!(debug_assertions) {
        return Ok(None);
    }
    std::env::var_os(STEAM_VARIABLE).map(|name| Package::named(&name.to_string_lossy())).transpose()
}

/// Where the Steam client is installed: the first of the places Steam's packages put it that
/// holds its library list. None without Steam.
pub fn steam_root() -> Result<Option<PathBuf>, String> {
    let Some(home) = dirs::home_dir() else { return Ok(None) };
    let data = dirs::data_dir().unwrap_or_else(|| home.join(".local/share"));
    steam_root_in(&home, &data, picked()?)
}

/// `steam_root` for a home folder, held to `pick`'s places when there is one: a picked Steam
/// that is not there is an error, never another Steam.
fn steam_root_in(home: &Path, data: &Path, pick: Option<Package>) -> Result<Option<PathBuf>, String> {
    let packages = pick.map_or_else(|| vec![Package::Deb, Package::Flatpak, Package::Snap], |p| vec![p]);
    let candidates: Vec<PathBuf> = packages.into_iter().flat_map(|p| p.roots(home, data)).collect();
    let real = |p: &Path| std::fs::canonicalize(p).unwrap_or_else(|_| p.to_path_buf());
    // ~/.steam's links may lead into another package's Steam.
    let others: Vec<PathBuf> = match pick {
        Some(Package::Deb) => vec![real(&home.join(".var/app").join(FLATPAK_APP)), real(&home.join("snap/steam"))],
        _ => Vec::new(),
    };
    let found = candidates
        .iter()
        .filter(|c| c.join("steamapps/libraryfolders.vdf").is_file())
        .map(|c| real(c))
        .find(|c| !others.iter().any(|o| c.starts_with(o)));
    if found.is_none() && pick.is_some() {
        let places = candidates.iter().map(|c| c.display().to_string()).collect::<Vec<_>>().join(", ");
        return Err(format!("the Steam {STEAM_VARIABLE} picks has no library list; looked in {places}. Start that Steam once and sign in"));
    }
    Ok(found)
}

/// $XDG_DATA_HOME, or ~/.local/share, as the Steam client gives it to the games it starts. None
/// without a home folder.
pub fn steam_data() -> Result<Option<PathBuf>, String> {
    let Some(home) = dirs::home_dir() else { return Ok(None) };
    let data = dirs::data_dir().unwrap_or_else(|| home.join(".local/share"));
    Ok(Some(steam_data_in(&home, data, steam_root()?.as_deref())))
}

fn steam_data_in(home: &Path, data: PathBuf, steam: Option<&Path>) -> PathBuf {
    let real = |p: PathBuf| std::fs::canonicalize(&p).unwrap_or(p);
    let (flatpak, snap) = (home.join(".var/app").join(FLATPAK_APP), home.join("snap/steam/common"));
    match steam {
        Some(root) if root.starts_with(real(flatpak.clone())) => flatpak.join("data"),
        Some(root) if root.starts_with(real(snap.clone())) => snap.join(".local/share"),
        _ => data,
    }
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
    Ok(Clients { steam: steam_command()?.is_some(), epic: false, gog: false, microsoft: false, ubisoft: false })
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

/// How far under a game's install folder its Windows executable is looked for: `Game/Binaries/Win64`
/// is three folders down.
const EXE_DEPTH: usize = 4;
/// And its Linux build's program: at the top, or in a folder or two such as `bin/x86_64`.
const ELF_DEPTH: usize = 2;

/// Whether `dir`, where Steam installed a game, holds the game's own Linux build and not its
/// Windows one: none of the files in it is named as one of `exes` (the game's Windows executables,
/// which may be patterns) and a Linux program is among them. Steam installs the Linux build of a
/// game that has one unless the player set the game to run through Proton, and Headstart loads
/// into the Windows build only. A game known by no executable (a Source game, which its mod
/// folder tells) has a Windows build where any .exe is. False where the folder cannot be read.
pub fn is_linux_build(dir: &Path, exes: &[String]) -> bool {
    let any = ["*.exe".to_string()];
    let exes = if exes.is_empty() { &any[..] } else { exes };
    let mut program = false;
    let mut level = vec![dir.to_path_buf()];
    // A level at a time, so a Windows executable near the top ends the look early.
    for depth in 0..=EXE_DEPTH {
        let mut next = Vec::new();
        for folder in &level {
            let Ok(read) = std::fs::read_dir(folder) else { continue };
            for e in read.flatten() {
                let Ok(kind) = e.file_type() else { continue };
                if kind.is_dir() {
                    if depth < EXE_DEPTH {
                        next.push(e.path());
                    }
                    continue;
                }
                let name = e.file_name();
                let name = name.to_string_lossy();
                if exes.iter().any(|x| crate::manifest::glob(x, &name)) {
                    return false;
                }
                if !program && depth <= ELF_DEPTH && kind.is_file() && is_linux_program(&e.path()) {
                    program = true;
                }
            }
        }
        level = next;
    }
    program
}

/// A Linux program: an executable ELF file that runs on its own, which a shared library (a .so,
/// such as the anti-cheat libraries some Windows builds carry for Proton) does not. An ELF file
/// is one when its type is EXEC, or DYN (a position-independent program, or a library) with an
/// interpreter to load it, which a library has not.
fn is_linux_program(path: &Path) -> bool {
    use std::io::Read;
    use std::os::unix::fs::PermissionsExt;
    if !std::fs::metadata(path).is_ok_and(|m| m.permissions().mode() & 0o111 != 0) {
        return false;
    }
    let mut head = Vec::new();
    // The ELF header and, mostly right after it, the program headers.
    if std::fs::File::open(path).and_then(|f| f.take(4096).read_to_end(&mut head)).is_err() {
        return false;
    }
    elf_runs_on_its_own(&head)
}

/// Whether `head`, the start of a file, is an ELF program that runs on its own (`is_linux_program`).
/// Little-endian only, as every Linux PC is. Program headers past `head` are not looked for.
fn elf_runs_on_its_own(head: &[u8]) -> bool {
    const ET_EXEC: u16 = 2;
    const ET_DYN: u16 = 3;
    const PT_INTERP: u32 = 3;
    if head.len() < 52 || head[..4] != *b"\x7fELF" || head[5] != 1 {
        return false;
    }
    // Offsets come from the file, so the reads are checked against overflow as well as its end.
    let u16_at = |at: usize| head.get(at..at.checked_add(2)?).map(|b| u16::from_le_bytes([b[0], b[1]]));
    let u32_at = |at: usize| head.get(at..at.checked_add(4)?).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
    let wide = match head[4] {
        1 => false,
        2 => true,
        _ => return false,
    };
    match u16_at(16) {
        Some(ET_EXEC) => return true,
        Some(ET_DYN) => {}
        _ => return false,
    }
    let (phoff, size_at, count_at) = if wide {
        (head.get(32..40).map(|b| u64::from_le_bytes(b.try_into().expect("eight bytes"))), 54, 56)
    } else {
        (u32_at(28).map(u64::from), 42, 44)
    };
    let (Some(phoff), Some(size), Some(count)) = (phoff, u16_at(size_at), u16_at(count_at)) else { return false };
    let Ok(phoff) = usize::try_from(phoff) else { return false };
    (0..usize::from(count)).any(|i| i.checked_mul(usize::from(size)).and_then(|at| phoff.checked_add(at)).and_then(u32_at) == Some(PT_INTERP))
}

/// The package whose Steam `root` is, its links already followed.
fn package_of(root: &Path, home: &Path) -> Package {
    let real = |p: PathBuf| std::fs::canonicalize(&p).unwrap_or(p);
    for (package, folder) in [(Package::Flatpak, home.join(".var/app").join(FLATPAK_APP)), (Package::Snap, home.join("snap/steam"))] {
        // The Steam folder itself may be a link out of the package's own.
        let linked = package.roots(home, home).into_iter().any(|r| real(r) == root);
        if linked || root.starts_with(real(folder)) {
            return package;
        }
    }
    Package::Deb
}

/// The command that hands an address to the Steam whose library Headstart reads, and the
/// arguments before the address.
fn steam_command() -> Result<Option<(PathBuf, Vec<String>)>, String> {
    let pick = picked()?;
    let root = steam_root()?;
    let package = match (&root, dirs::home_dir()) {
        (Some(root), Some(home)) => pick.or_else(|| Some(package_of(root, &home))),
        _ => None,
    };
    let path = std::env::var_os("PATH").unwrap_or_default();
    Ok(steam_command_for(&path, root.as_deref(), package, pick.is_some()))
}

/// `steam_command` for the Steam at `root`: its package's own command, else the client's launcher
/// script for one outside a sandbox. A Steam with no library yet is the steam on PATH.
fn steam_command_for(path: &std::ffi::OsStr, root: Option<&Path>, package: Option<Package>, is_picked: bool) -> Option<(PathBuf, Vec<String>)> {
    let own = steam_command_on(path, package);
    if own.is_some() || matches!(package, Some(Package::Snap | Package::Flatpak)) {
        return own;
    }
    // A removed .deb leaves its library behind, and the Snap's steam is then the one installed.
    let other = if is_picked { None } else { steam_command_on(path, None) };
    other.or_else(|| root.map(|r| r.join("steam.sh")).filter(|p| p.is_file()).map(|p| (p, Vec::new())))
}

fn steam_command_on(path: &std::ffi::OsStr, package: Option<Package>) -> Option<(PathBuf, Vec<String>)> {
    let (program, args): (&str, &[&str]) = match package {
        None | Some(Package::Deb) => ("steam", &[]),
        Some(Package::Snap) => ("snap", &["run", "steam"]),
        Some(Package::Flatpak) => ("flatpak", &["run", FLATPAK_APP]),
    };
    std::env::split_paths(path)
        // Snap puts a steam of its own on PATH.
        .filter(|d| package != Some(Package::Deb) || !d.ends_with("snap/bin"))
        .map(|d| d.join(program))
        .find(|p| p.is_file())
        .map(|p| (p, args.iter().map(|a| a.to_string()).collect()))
}

/// Hands the launch to its store, the way the store's own shortcut does: a steam:// address to
/// the running Steam client, which starts the game through Proton. Returns once the store has
/// it; the game itself starts after.
pub fn launch(l: &Launch) -> Result<(), Error> {
    let (program, args): (PathBuf, Vec<String>) = match l.store {
        Store::Steam => {
            let (steam, mut args) = steam_command()
                .map_err(Error::Invalid)?
                .ok_or_else(|| Error::Invalid("Steam is not installed, so HeadStart cannot start a Steam game".into()))?;
            args.push(l.file.clone());
            (steam, args)
        }
        other => return Err(Error::Invalid(format!("HeadStart on Linux starts games through Steam only, and this one is installed from {}", other.label()))),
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

    /// The start of a 64-bit little-endian ELF file of `kind` (2 EXEC, 3 DYN), with one program
    /// header of type `segment` (3 is PT_INTERP) right after the ELF header.
    fn elf(kind: u16, segment: u32) -> Vec<u8> {
        let mut b = vec![0u8; 64 + 56];
        b[..4].copy_from_slice(b"\x7fELF");
        b[4] = 2;
        b[5] = 1;
        b[16..18].copy_from_slice(&kind.to_le_bytes());
        b[32..40].copy_from_slice(&64u64.to_le_bytes());
        b[54..56].copy_from_slice(&56u16.to_le_bytes());
        b[56..58].copy_from_slice(&1u16.to_le_bytes());
        b[64..68].copy_from_slice(&segment.to_le_bytes());
        b
    }

    #[test]
    fn a_program_is_one_that_runs_on_its_own_and_a_shared_library_is_not() {
        assert!(elf_runs_on_its_own(&elf(2, 1)), "EXEC");
        assert!(elf_runs_on_its_own(&elf(3, 3)), "a position-independent program, with its interpreter");
        assert!(!elf_runs_on_its_own(&elf(3, 1)), "a shared library, with none");
        let mut thirty_two = vec![0u8; 52 + 32];
        thirty_two[..6].copy_from_slice(b"\x7fELF\x01\x01");
        thirty_two[16] = 3;
        thirty_two[28] = 52;
        thirty_two[42] = 32;
        thirty_two[44] = 1;
        thirty_two[52] = 3;
        assert!(elf_runs_on_its_own(&thirty_two), "a 32-bit program");
        assert!(!elf_runs_on_its_own(b"\x7fELF\x02\x01\x01"), "cut short");
        assert!(!elf_runs_on_its_own(&elf(2, 1)[..40]), "cut short before its type is whole");
        let mut big = elf(2, 1);
        big[5] = 2;
        assert!(!elf_runs_on_its_own(&big), "big-endian");
        let mut far = elf(3, 3);
        far[32..40].copy_from_slice(&u64::MAX.to_le_bytes());
        assert!(!elf_runs_on_its_own(&far), "program headers out of reach");
    }

    /// A fresh folder under the system's temporary one, with `files` in it: a path, and whether
    /// it is a Linux program (else a plain file).
    fn install(name: &str, files: &[(&str, bool)]) -> PathBuf {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("headstart-linux-build-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        for (path, program) in files {
            let file = dir.join(path);
            std::fs::create_dir_all(file.parent().unwrap()).unwrap();
            std::fs::write(&file, if *program { elf(2, 1) } else { b"MZ\x90\x00".to_vec() }).unwrap();
            if *program {
                std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
            }
        }
        dir
    }

    #[test]
    fn a_game_s_data_folder_is_its_steam_s() {
        let (home, data) = (Path::new("/home/none"), PathBuf::from("/home/none/.local/share"));
        for (steam, folder) in [
            (None, "/home/none/.local/share"),
            (Some("/home/none/.local/share/Steam"), "/home/none/.local/share"),
            (Some("/home/none/.steam/debian-installation"), "/home/none/.local/share"),
            (Some("/home/none/.var/app/com.valvesoftware.Steam/.local/share/Steam"), "/home/none/.var/app/com.valvesoftware.Steam/data"),
            (Some("/home/none/snap/steam/common/.local/share/Steam"), "/home/none/snap/steam/common/.local/share"),
        ] {
            assert_eq!(steam_data_in(home, data.clone(), steam.map(Path::new)), Path::new(folder), "{steam:?}");
        }
    }

    #[test]
    fn a_folder_with_a_linux_program_and_no_windows_executable_is_a_linux_build() {
        let exes = vec!["Amnesia.exe".to_string(), "Amnesia_NoSteam.exe".to_string()];
        let linux = install("amnesia", &[("Amnesia.bin.x86_64", true), ("maps/a/b/c.map", false)]);
        assert!(is_linux_build(&linux, &exes));
        // A Windows build that carries a Linux library for Proton (an anti-cheat's .so) is no Linux build.
        let proton = install("proton", &[("EasyAntiCheat/easyanticheat_x64.so", false), ("Game.dll", false)]);
        std::fs::write(proton.join("EasyAntiCheat/easyanticheat_x64.so"), elf(3, 1)).unwrap();
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(proton.join("EasyAntiCheat/easyanticheat_x64.so"), std::fs::Permissions::from_mode(0o755)).unwrap();
        }
        assert!(!is_linux_build(&proton, &exes));
        let windows = install("amnesia-win", &[("Amnesia.exe", false), ("redist/x.bin", true)]);
        assert!(!is_linux_build(&windows, &exes));
        // Steam's Windows depot of a game named in another case, or found by a pattern.
        let deep = install("deep", &[("Game/Binaries/Win64/FSD-WIN64-SHIPPING.EXE", false), ("launch.sh.bin", true)]);
        assert!(!is_linux_build(&deep, &["FSD-Win64-Shipping.exe".to_string()]));
        assert!(!is_linux_build(&deep, &["FSD-*.exe".to_string()]));
        for dir in [linux, proton, windows, deep] {
            std::fs::remove_dir_all(dir).unwrap();
        }
    }

    #[test]
    fn a_folder_that_shows_neither_build_is_no_linux_build() {
        let exes = vec!["Game.exe".to_string()];
        // A program that is not runnable, or not ELF, or deeper than a Linux build puts one.
        let plain = install("plain", &[("data.pak", false), ("a/b/c/game", true)]);
        assert!(!is_linux_build(&plain, &exes));
        assert!(!is_linux_build(&plain.join("not-there"), &exes));
        let linux = install("no-exes", &[("game", true)]);
        assert!(is_linux_build(&linux, &exes));
        // Black Mesa's shape: a Source game, known by its mod folder and by no executable.
        let source = install("source", &[("bms_linux", true), ("bin/libtier0.so", false)]);
        assert!(is_linux_build(&source, &[]));
        let source_windows = install("source-win", &[("bms.exe", false), ("bin/x64/srcds.exe", false)]);
        assert!(!is_linux_build(&source_windows, &[]));
        for dir in [plain, linux, source, source_windows] {
            std::fs::remove_dir_all(dir).unwrap();
        }
    }

    #[test]
    fn a_picked_steam_is_the_only_one_looked_for() {
        let dir = tempfile::tempdir().unwrap();
        let home = std::fs::canonicalize(dir.path()).unwrap();
        let data = home.join(".local/share");
        let deb = data.join("Steam");
        let snap = home.join("snap/steam/common/.local/share/Steam");
        for root in [&deb, &snap] {
            std::fs::create_dir_all(root.join("steamapps")).unwrap();
            std::fs::write(root.join("steamapps/libraryfolders.vdf"), b"").unwrap();
        }
        let root = |pick| steam_root_in(&home, &data, pick);
        assert_eq!(root(None), Ok(Some(deb.clone())));
        assert_eq!(root(Some(Package::Deb)), Ok(Some(deb)));
        assert_eq!(root(Some(Package::Snap)), Ok(Some(snap)));
        assert!(root(Some(Package::Flatpak)).unwrap_err().contains(".var/app/com.valvesoftware.Steam"));
        std::fs::remove_dir_all(data.join("Steam")).unwrap();
        std::fs::create_dir(home.join(".steam")).unwrap();
        std::os::unix::fs::symlink(home.join("snap/steam/common/.local/share/Steam"), home.join(".steam/steam")).unwrap();
        assert!(root(Some(Package::Deb)).is_err(), "the link leads to the Snap's Steam");
        assert!(Package::named("apt").unwrap_err().contains("deb, snap or flatpak"));
    }

    #[test]
    fn a_steam_is_known_by_the_folder_it_is_in() {
        let dir = tempfile::tempdir().unwrap();
        let home = std::fs::canonicalize(dir.path()).unwrap();
        let data = home.join(".local/share");
        let add = |root: &Path| {
            std::fs::create_dir_all(root.join("steamapps")).unwrap();
            std::fs::write(root.join("steamapps/libraryfolders.vdf"), b"").unwrap();
        };
        let found = || package_of(&steam_root_in(&home, &data, None).unwrap().unwrap(), &home);
        let snap = home.join("snap/steam/common/.local/share/Steam");
        add(&snap);
        assert_eq!(found(), Package::Snap);
        add(&home.join(".var/app/com.valvesoftware.Steam/.local/share/Steam"));
        assert_eq!(found(), Package::Flatpak);
        add(&data.join("Steam"));
        assert_eq!(found(), Package::Deb);
        std::fs::create_dir(home.join(".steam")).unwrap();
        std::os::unix::fs::symlink(&snap, home.join(".steam/steam")).unwrap();
        assert_eq!(found(), Package::Snap, "the link leads to the Snap's Steam");
    }

    #[test]
    fn a_steam_folder_linked_to_another_place_keeps_its_package() {
        let dir = tempfile::tempdir().unwrap();
        let home = std::fs::canonicalize(dir.path()).unwrap();
        let games = home.join("games/Steam");
        std::fs::create_dir_all(&games).unwrap();
        let data = home.join(".var/app/com.valvesoftware.Steam/.local/share");
        std::fs::create_dir_all(&data).unwrap();
        std::os::unix::fs::symlink(&games, data.join("Steam")).unwrap();
        assert_eq!(package_of(&games, &home), Package::Flatpak);
    }

    #[test]
    fn a_library_is_opened_by_the_steam_that_is_installed() {
        let dir = tempfile::tempdir().unwrap();
        let (snap, usr, root) = (dir.path().join("snap/bin"), dir.path().join("usr/bin"), dir.path().join("Steam"));
        for file in [snap.join("steam"), usr.join("steam"), root.join("steam.sh")] {
            std::fs::create_dir_all(file.parent().unwrap()).unwrap();
            std::fs::write(file, b"").unwrap();
        }
        let command = |folders: &[&PathBuf], package, is_picked| {
            let path = std::env::join_paths(folders).unwrap();
            steam_command_for(&path, Some(&root), Some(package), is_picked).map(|(program, _)| program)
        };
        assert_eq!(command(&[&snap, &usr], Package::Deb, false), Some(usr.join("steam")));
        assert_eq!(command(&[&snap], Package::Deb, false), Some(snap.join("steam")), "the .deb is gone");
        assert_eq!(command(&[&snap], Package::Deb, true), Some(root.join("steam.sh")));
        assert_eq!(command(&[], Package::Deb, false), Some(root.join("steam.sh")));
        assert_eq!(command(&[&usr], Package::Flatpak, false), None, "never its script outside the sandbox");
    }

    #[test]
    fn each_steam_is_started_by_its_own_command() {
        let dir = tempfile::tempdir().unwrap();
        let (snap, usr) = (dir.path().join("snap/bin"), dir.path().join("usr/bin"));
        for (folder, programs) in [(&snap, &["steam"][..]), (&usr, &["steam", "snap", "flatpak"][..])] {
            std::fs::create_dir_all(folder).unwrap();
            for p in programs {
                std::fs::write(folder.join(p), b"").unwrap();
            }
        }
        let path = std::env::join_paths([&snap, &usr]).unwrap();
        let command = |pick| steam_command_on(&path, pick).unwrap();
        assert_eq!(command(None), (snap.join("steam"), vec![]));
        assert_eq!(command(Some(Package::Deb)), (usr.join("steam"), vec![]));
        assert_eq!(command(Some(Package::Snap)), (usr.join("snap"), vec!["run".to_string(), "steam".to_string()]));
        assert_eq!(command(Some(Package::Flatpak)), (usr.join("flatpak"), vec!["run".to_string(), FLATPAK_APP.to_string()]));
    }

    #[test]
    fn the_steam_root_found_holds_its_library_list() {
        let home = dirs::home_dir().unwrap();
        if let Some(root) = steam_root_in(&home, &dirs::data_dir().unwrap(), None).unwrap() {
            assert!(root.join("steamapps/libraryfolders.vdf").is_file());
        }
    }
}
