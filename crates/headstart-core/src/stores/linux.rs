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
            let steam = steam_command().ok_or_else(|| Error::Invalid("Steam is not installed, so HeadStart cannot start a Steam game".into()))?;
            (steam, vec![l.file.clone()])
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
    fn the_steam_root_found_holds_its_library_list() {
        if let Some(root) = steam_root().unwrap() {
            assert!(root.join("steamapps/libraryfolders.vdf").is_file());
        }
    }
}
