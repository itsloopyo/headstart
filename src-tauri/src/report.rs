// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a problem report for a game carries from disk.

use std::path::Path;

use headstart_core::prefs::game;
use headstart_core::profiled::Profiled;
use headstart_core::{backend, inject, process};
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::games::backends;
use crate::App;

/// How many of the log's last lines a problem report carries.
const REPORT_LOG_LINES: usize = 200;

#[derive(Serialize)]
pub struct ReportFiles {
    version: String,
    exe: String,
    dll: String,
    /// When the loaded backend DLL was written, in milliseconds since 1970: it tells one build from another.
    dll_written_ms: u64,
    /// The profile file that names the game; null for a game no profile names.
    profile: Option<String>,
    options_path: String,
    /// Null when the game's options file does not exist yet.
    options: Option<String>,
    log: String,
    /// Null when the backend has written no log for this game.
    log_tail: Option<Vec<String>>,
}

/// A file's text as the player would read it in Notepad: UTF-16 by its byte order mark, else
/// UTF-8 or ANSI with what does not decode shown as replacement characters.
fn report_text(bytes: &[u8]) -> String {
    match bytes.strip_prefix(&[0xFF, 0xFE]) {
        Some(utf16) => String::from_utf16_lossy(&utf16.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>()),
        None => String::from_utf8_lossy(bytes.strip_prefix(&[0xEF, 0xBB, 0xBF]).unwrap_or(bytes)).into_owned(),
    }
}

/// A path as a report shows it. A report is pasted where others read it, and a path under
/// the player's profile folder carries their Windows user name, so the folder is named
/// `%USERPROFILE%`; on Linux, where it carries their user name the same way, `~`.
fn shown(path: &Path, home: Option<&Path>) -> String {
    match home.and_then(|home| path.strip_prefix(home).ok()) {
        Some(rest) => format!("{HOME}{}{}", std::path::MAIN_SEPARATOR, rest.display()),
        None => path.display().to_string(),
    }
}

/// What a report shows in place of the home folder.
const HOME: &str = if cfg!(windows) { "%USERPROFILE%" } else { "~" };

/// Text that holds paths as a report shows it, for the same reason as `shown`: the home
/// folder wherever it stands as a whole folder name, in any case. On Linux also as a backend
/// under Wine writes it, `Z:\home\name`.
fn without_home(text: &str, home: Option<&Path>) -> String {
    let Some(home) = home else { return text.to_string() };
    let home = home.display().to_string();
    let text = without(text, &home);
    if cfg!(windows) {
        text
    } else {
        without(&text, &home.replace('/', "\\"))
    }
}

fn without(text: &str, home: &str) -> String {
    let home = home.to_ascii_lowercase();
    // Lowering ASCII keeps every byte where it was, so a match here is at the same place in `text`.
    let lowered = text.to_ascii_lowercase();
    let ends_a_name = |c: char| c.is_control() || r#"\/:*?"<>|"#.contains(c);
    let mut out = String::with_capacity(text.len());
    let mut from = 0;
    while let Some(found) = lowered[from..].find(&home) {
        let at = from + found;
        let after = at + home.len();
        out.push_str(&text[from..at]);
        if text[after..].chars().next().is_none_or(ends_a_name) {
            out.push_str(HOME);
        } else {
            out.push_str(&text[at..after]);
        }
        from = after;
    }
    out.push_str(&text[from..]);
    out
}

/// Text the page put together to be copied and pasted elsewhere, as a report shows it.
#[tauri::command]
pub fn shown_text(text: String) -> String {
    without_home(&text, dirs::home_dir().as_deref())
}

/// What a problem report for a game needs from disk.
#[tauri::command]
pub async fn report_files(app: AppHandle, pid: u32) -> Result<ReportFiles, String> {
    app.state::<App>().ready()?;
    let version = app.package_info().version.to_string();
    tauri::async_runtime::spawn_blocking(move || -> Result<ReportFiles, String> {
        // Not through options::game_files: a profile or options file that no longer parses is what a report is for.
        let probe = process::probe(pid).map_err(|e| e.to_string())?;
        let catalog = app.state::<crate::packages::Packages>().catalog();
        let (id, package) = backends(&app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
        let dll = id.dll.ok_or_else(|| format!("Headstart has no backend for {}", id.info.label))?;
        // A package has no profile file: what it loads is in the backend's log.
        let profile = match id.info.profile {
            Some(Profiled::Named { path, .. }) if package.is_none() => Some(path),
            _ => None,
        };
        let dll = inject::loaded_dll(pid, &dll).map_err(|e| e.to_string())?;
        let written = std::fs::metadata(&dll)
            .and_then(|m| m.modified())
            .map_err(|e| format!("reading when {} was written: {e}", dll.display()))?;
        let dll_written_ms = written.duration_since(std::time::UNIX_EPOCH).map_err(|e| e.to_string())?.as_millis() as u64;
        let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
        let options_path = game::path(&dll, &exe).map_err(|e| e.to_string())?;
        let options = match std::fs::read(&options_path) {
            Ok(bytes) => Some(report_text(&bytes)),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
            Err(e) => return Err(format!("reading {}: {e}", options_path.display())),
        };
        let log = backend::log_path(&dll, &exe, pid).map_err(|e| e.to_string())?;
        let log_tail = backend::log_tail(&log, REPORT_LOG_LINES).map_err(|e| e.to_string())?;
        let home = dirs::home_dir();
        let home = home.as_deref();
        Ok(ReportFiles {
            version,
            exe: shown(&exe, home),
            dll: shown(&dll, home),
            dll_written_ms,
            profile: profile.map(|p| shown(&p, home)),
            options_path: shown(&options_path, home),
            options: options.map(|text| without_home(&text, home)),
            log: shown(&log, home),
            log_tail: log_tail.map(|lines| lines.iter().map(|line| without_home(line, home)).collect()),
        })
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_report_reads_an_options_file_saved_as_utf_16_ansi_or_utf_8() {
        let utf16: Vec<u8> = [0xFF, 0xFE].into_iter().chain("[View]\r\nGameFov = 80".encode_utf16().flat_map(u16::to_le_bytes)).collect();
        assert_eq!(report_text(&utf16), "[View]\r\nGameFov = 80");
        assert_eq!(report_text(b"Name = Caf\xE9"), "Name = Caf\u{FFFD}");
        assert_eq!(report_text(b"\xEF\xBB\xBF[View]"), "[View]");
    }

    #[cfg(not(windows))]
    #[test]
    fn a_report_s_paths_name_the_home_folder_and_not_the_player() {
        let home = Some(Path::new("/home/jane"));
        assert_eq!(shown(Path::new("/home/jane/.local/share/x.log"), home), "~/.local/share/x.log");
        assert_eq!(shown(Path::new("/home/janet/x.ini"), home), "/home/janet/x.ini");
        assert_eq!(without_home(r"settings in Z:\home\jane\.config\g.ini and /home/jane/x", home), r"settings in Z:~\.config\g.ini and ~/x");
        assert_eq!(without_home("/home/janet/x", home), "/home/janet/x");
    }

    #[cfg(windows)]
    #[test]
    fn a_report_s_paths_name_the_profile_folder_and_not_the_player() {
        let home = Some(Path::new(r"C:\Users\Jane Doe"));
        assert_eq!(
            shown(Path::new(r"C:\Users\Jane Doe\AppData\Local\com.cameraunlock.desktop\logs\Game.log"), home),
            r"%USERPROFILE%\AppData\Local\com.cameraunlock.desktop\logs\Game.log"
        );
        assert_eq!(shown(Path::new(r"D:\Games\X\x.exe"), home), r"D:\Games\X\x.exe");
        assert_eq!(shown(Path::new(r"C:\Users\Jane Doe 2\x.ini"), home), r"C:\Users\Jane Doe 2\x.ini");
        assert_eq!(shown(Path::new(r"C:\Users\Jane Doe\x.ini"), None), r"C:\Users\Jane Doe\x.ini");
        assert_eq!(
            without_home(r"log: opened C:\Users\Jane Doe\AppData\Local\x.log for C:\Games\x.exe", home),
            r"log: opened %USERPROFILE%\AppData\Local\x.log for C:\Games\x.exe"
        );
        assert_eq!(without_home(r"C:\Users\Jane Doe 2\x.ini", home), r"C:\Users\Jane Doe 2\x.ini");
        assert_eq!(without_home(r#"dir="c:\users\jane doe" log=C:\Users\Jane Doe/x.log"#, home), r#"dir="%USERPROFILE%" log=%USERPROFILE%/x.log"#);
        assert_eq!(without_home(r"in C:\Users\Jane Doe", home), "in %USERPROFILE%");
    }
}
