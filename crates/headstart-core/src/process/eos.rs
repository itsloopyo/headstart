// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Epic Online Services bootstrapper that starts a game with Easy Anti-Cheat through EOS,
//! found from the files around the game's executable (`Probe::eos_anticheat`).

use std::path::Path;

use super::probe::{in_windows_directory, Above};

/// The files that install the Epic Online Services, Easy Anti-Cheat's EOS service among
/// them, beside an EOS bootstrapper.
const EOS_SERVICES_INSTALLERS: &[&str] = &["EpicOnlineServicesInstaller.exe", "InstallEOSServices.bat"];

/// The largest bootstrapper ini read; the EOS bootstrapper's is a few lines.
const EOS_INI_LIMIT: u64 = 64 << 10;

/// The EOS bootstrapper that starts `exe` (see `Probe::eos_anticheat`), or `exe` itself
/// when it is one, as its path, from the executable's folder (whose entries are
/// `exe_dir_names`) and the folders `above` it. Only a folder that holds an
/// EOS services installer has its inis read; a bootstrapper's ini there that does not read
/// is an error, since the anti-cheat could not be ruled out.
pub(super) fn eos_anticheat(exe: &Path, exe_dir_names: &[String], above: &[Above]) -> Result<Option<String>, String> {
    let has = |names: &[String], want: &str| names.iter().any(|n| n.eq_ignore_ascii_case(want));
    let Some(exe_dir) = exe.parent() else { return Ok(None) };
    let beside = (!in_windows_directory(exe_dir)).then_some((exe_dir, exe_dir_names));
    for (dir, names) in beside.into_iter().chain(above.iter().map(|a| (a.dir.as_path(), a.names.as_slice()))) {
        if !EOS_SERVICES_INSTALLERS.iter().any(|i| has(names, i)) {
            continue;
        }
        for ini in names {
            let Some(stem) = ini.len().checked_sub(4).filter(|&n| ini.is_char_boundary(n) && ini[n..].eq_ignore_ascii_case(".ini")).map(|n| &ini[..n]) else {
                continue;
            };
            let bootstrapper = format!("{stem}.exe");
            if !has(names, &bootstrapper) {
                continue;
            }
            let path = dir.join(ini);
            let failed = |why: String| format!("reading {} to look for EOS anti-cheat: {why}", path.display());
            let bytes = match std::fs::metadata(&path) {
                Ok(m) if m.is_dir() => continue,
                Ok(m) if m.len() > EOS_INI_LIMIT => return Err(failed(format!("{} bytes, more than a bootstrapper's ini", m.len()))),
                Ok(_) => std::fs::read(&path).map_err(|e| failed(e.to_string()))?,
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => continue,
                Err(e) => return Err(failed(e.to_string())),
            };
            let text = ini_text(&bytes).map_err(failed)?;
            let is_exe = dir == exe_dir && exe.file_name().is_some_and(|n| n.eq_ignore_ascii_case(bootstrapper.as_str()));
            if eos_ini_starts(&text, dir, exe, is_exe) {
                return Ok(Some(dir.join(bootstrapper).display().to_string()));
            }
        }
    }
    Ok(None)
}

/// An ini file's text: UTF-16 when it starts with a UTF-16 byte order mark, UTF-8 (a
/// mark dropped) otherwise.
fn ini_text(bytes: &[u8]) -> Result<String, String> {
    let utf16 = |b: &[u8], unit: fn([u8; 2]) -> u16| {
        if b.len() % 2 != 0 {
            return Err("UTF-16 with an odd number of bytes".to_string());
        }
        String::from_utf16(&b.chunks_exact(2).map(|c| unit([c[0], c[1]])).collect::<Vec<_>>()).map_err(|e| format!("bad UTF-16: {e}"))
    };
    match bytes {
        [0xFF, 0xFE, rest @ ..] => utf16(rest, u16::from_le_bytes),
        [0xFE, 0xFF, rest @ ..] => utf16(rest, u16::from_be_bytes),
        [0xEF, 0xBB, 0xBF, rest @ ..] => Ok(String::from_utf8_lossy(rest).into_owned()),
        _ => Ok(String::from_utf8_lossy(bytes).into_owned()),
    }
}

/// Whether an EOS bootstrapper ini in `dir` starts a game with the EOS services: NoOperation
/// is not 1, and its ApplicationPath, taken from `dir`, is `exe` (case, slashes, `.` and
/// `..` aside), or names any game when `exe` is the bootstrapper itself (`is_exe`).
fn eos_ini_starts(text: &str, dir: &Path, exe: &Path, is_exe: bool) -> bool {
    let value = |key: &str| {
        text.lines().find_map(|l| {
            let (k, v) = l.split_once('=')?;
            let v = v.trim();
            let v = v.strip_prefix('"').and_then(|q| q.strip_suffix('"')).unwrap_or(v);
            k.trim().eq_ignore_ascii_case(key).then_some(v.trim())
        })
    };
    let Some(app) = value("ApplicationPath").filter(|a| !a.is_empty()) else { return false };
    if value("NoOperation") == Some("1") {
        return false;
    }
    if is_exe {
        return true;
    }
    let parts = |p: &Path| -> Vec<String> {
        let mut out: Vec<String> = Vec::new();
        for c in p.components() {
            match c {
                std::path::Component::CurDir => {}
                std::path::Component::ParentDir => {
                    out.pop();
                }
                c => out.push(c.as_os_str().to_string_lossy().to_lowercase()),
            }
        }
        out
    };
    // The ini names the path with either slash; each OS splits a path only at its own.
    let app = if cfg!(windows) { app.replace('/', "\\") } else { app.replace('\\', "/") };
    parts(&dir.join(app)) == parts(exe)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::process::probe::{above, entry_names, files_of};

    /// Ready or Not's install: the bootstrapper and its ini at the root, the EOS services
    /// installer beside them, the shipping exe three folders down beside the EOS SDK.
    fn ready_or_not(ini: &str, installer: &str) -> (tempfile::TempDir, std::path::PathBuf) {
        let root = tempfile::tempdir().unwrap();
        let bin = root.path().join("ReadyOrNot").join("Binaries").join("Win64");
        std::fs::create_dir_all(bin.join("RedpointEOS").join("x64")).unwrap();
        std::fs::write(bin.join("RedpointEOS").join("EOSSDK-Win64-Shipping.dll"), b"").unwrap();
        let exe = bin.join("ReadyOrNotSteam-Win64-Shipping.exe");
        std::fs::write(&exe, b"").unwrap();
        std::fs::write(root.path().join("ReadyOrNot.exe"), b"").unwrap();
        std::fs::write(root.path().join("ReadyOrNot.ini"), ini).unwrap();
        if !installer.is_empty() {
            std::fs::write(root.path().join(installer), b"").unwrap();
        }
        (root, exe)
    }

    fn eos(exe: &Path) -> Result<Option<String>, String> {
        let dir = exe.parent().unwrap();
        eos_anticheat(exe, &entry_names(dir), &above(dir))
    }

    const RON_INI: &str = "ApplicationPath=ReadyOrNot\\Binaries\\Win64\\ReadyOrNotSteam-Win64-Shipping.exe\r\nWorkingDirectory=\r\nClientDirectory=\r\nWaitForExit=1\r\nNoOperation=0\r\n";

    #[test]
    fn an_eos_bootstrapper_that_starts_the_game_is_found() {
        for installer in ["InstallEOSServices.bat", "EpicOnlineServicesInstaller.exe"] {
            let (root, exe) = ready_or_not(RON_INI, installer);
            let found = eos(&exe).unwrap();
            assert_eq!(found, Some(root.path().join("ReadyOrNot.exe").display().to_string()));
            let p = files_of(&exe);
            assert_eq!(crate::engine::anticheat(&p), Some("Easy Anti-Cheat"), "{p:?}");
        }
        let (_root, exe) = ready_or_not(&RON_INI.replace('\\', "/").to_uppercase(), "InstallEOSServices.bat");
        assert!(eos(&exe).unwrap().is_some(), "case and slashes aside");
    }

    #[test]
    fn the_eos_bootstrapper_itself_is_found() {
        let (root, _) = ready_or_not(RON_INI, "InstallEOSServices.bat");
        let bootstrapper = root.path().join("ReadyOrNot.exe");
        assert_eq!(eos(&bootstrapper), Ok(Some(bootstrapper.display().to_string())));
        let (root, _) = ready_or_not(&RON_INI.replace("NoOperation=0", "NoOperation=1"), "InstallEOSServices.bat");
        assert_eq!(eos(&root.path().join("ReadyOrNot.exe")), Ok(None));
    }

    #[test]
    fn the_eos_sdk_without_a_bootstrapper_is_not_anticheat() {
        let (root, exe) = ready_or_not(RON_INI, "");
        assert_eq!(eos(&exe), Ok(None), "no EOS services installer");
        std::fs::write(root.path().join("InstallEOSServices.bat"), b"").unwrap();
        std::fs::remove_file(root.path().join("ReadyOrNot.exe")).unwrap();
        assert_eq!(eos(&exe), Ok(None), "an ini with no bootstrapper of its name");
        let p = files_of(&exe);
        assert_eq!(crate::engine::anticheat(&p), None);
        assert_eq!(p.anticheat_read_error, None);
    }

    #[test]
    fn a_bootstrapper_that_does_nothing_or_starts_another_exe_is_not_anticheat() {
        let (_root, exe) = ready_or_not(&RON_INI.replace("NoOperation=0", "NoOperation=1"), "InstallEOSServices.bat");
        assert_eq!(eos(&exe), Ok(None));
        let (_root, exe) = ready_or_not(&RON_INI.replace("ReadyOrNotSteam-", "Other-"), "InstallEOSServices.bat");
        assert_eq!(eos(&exe), Ok(None));
        let (_root, exe) = ready_or_not("ApplicationPath=\r\nNoOperation=0\r\n", "InstallEOSServices.bat");
        assert_eq!(eos(&exe), Ok(None));
    }

    #[test]
    fn a_bootstrapper_ini_with_a_mark_in_utf16_or_quoted_or_with_dots_is_read() {
        let utf16 = |be: bool| -> Vec<u8> {
            let mut out = if be { vec![0xFE, 0xFF] } else { vec![0xFF, 0xFE] };
            for u in RON_INI.encode_utf16() {
                out.extend(if be { u.to_be_bytes() } else { u.to_le_bytes() });
            }
            out
        };
        let mut bom = b"\xEF\xBB\xBF".to_vec();
        bom.extend(RON_INI.as_bytes());
        let quoted = RON_INI.replacen("ApplicationPath=", "ApplicationPath=\"", 1).replacen(".exe\r\n", ".exe\"\r\n", 1);
        let dots = RON_INI.replacen(r"=ReadyOrNot\Binaries", r"=.\ReadyOrNot\Content\..\Binaries", 1);
        for bytes in [bom, utf16(false), utf16(true), quoted.into_bytes(), dots.into_bytes()] {
            let (root, exe) = ready_or_not(RON_INI, "InstallEOSServices.bat");
            std::fs::write(root.path().join("ReadyOrNot.ini"), &bytes).unwrap();
            assert!(eos(&exe).unwrap().is_some(), "{bytes:?}");
        }
    }

    #[test]
    fn a_bootstrapper_ini_that_cannot_be_taken_in_is_an_error() {
        let (root, exe) = ready_or_not(RON_INI, "InstallEOSServices.bat");
        std::fs::write(root.path().join("ReadyOrNot.ini"), [0xFF, 0xFE, 0x41]).unwrap();
        assert!(eos(&exe).unwrap_err().contains("odd number of bytes"));
        std::fs::write(root.path().join("ReadyOrNot.ini"), vec![b';'; (EOS_INI_LIMIT + 1) as usize]).unwrap();
        assert!(eos(&exe).unwrap_err().contains("more than a bootstrapper's ini"));
        let p = files_of(&exe);
        assert!(p.anticheat_read_error.is_some() && p.eos_anticheat.is_none(), "{p:?}");
    }
}
