// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Start with Windows: the Run value under HKCU, named for the product so Tauri's NSIS
//! uninstaller deletes it, and Task Manager's switch for it under StartupApproved. On Linux the
//! same switch is an XDG autostart entry, `headstart.desktop` in `~/.config/autostart`.

use std::path::Path;

use serde::Serialize;
use tauri::State;

use crate::App;

#[cfg(windows)]
const RUN: &str = r"Software\Microsoft\Windows\CurrentVersion\Run";
#[cfg(windows)]
const APPROVED: &str = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";
/// The product name. Tauri's NSIS uninstaller deletes `Run\${PRODUCTNAME}` unless it is updating.
#[cfg(windows)]
const NAME: &str = "Headstart";
/// The argument a login start passes, so Headstart starts in the tray.
pub const HIDDEN: &str = "--hidden";

/// What the page shows for the Start with Windows switch.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct StartupView {
    pub on: bool,
    /// Another executable the Run value starts, such as an old install or a dev build.
    pub other: Option<String>,
}

/// The Run value's text for `exe`.
#[cfg(windows)]
fn run_value(exe: &Path) -> String {
    format!("\"{}\" {HIDDEN}", exe.display())
}

/// The executable a Run value starts: the quoted path, or the text up to the first space.
#[cfg_attr(not(windows), allow(dead_code))]
fn run_exe(value: &str) -> &str {
    let value = value.trim_start();
    match value.strip_prefix('"') {
        Some(rest) => rest.split('"').next().unwrap_or(rest),
        None => value.split(' ').next().unwrap_or(value),
    }
}

/// The switch reads on only when the Run value starts this executable and Task Manager has
/// not turned it off. Task Manager writes a binary value whose first byte is 02 while the
/// entry is on and 03 once it is turned off.
#[cfg(windows)]
pub fn view(run: Option<&str>, approved: Option<&[u8]>, exe: &Path) -> StartupView {
    let Some(run) = run else { return StartupView { on: false, other: None } };
    let named = run_exe(run);
    if named.to_lowercase() != exe.display().to_string().to_lowercase() {
        return StartupView { on: false, other: Some(named.to_string()) };
    }
    let on = match approved {
        None => true,
        Some(bytes) => bytes.first() == Some(&0x02),
    };
    StartupView { on, other: None }
}

/// Whether a start with these arguments shows the window: a login start stays in the tray,
/// and a second launch from the Run value while Headstart runs leaves the window as it is.
pub fn shows_window(args: &[String]) -> bool {
    !args.iter().any(|a| a == HIDDEN)
}

#[cfg(windows)]
pub(crate) mod registry {
    use windows_sys::Win32::Foundation::{ERROR_FILE_NOT_FOUND, ERROR_MORE_DATA, ERROR_SUCCESS};
    use windows_sys::Win32::System::Registry::{
        RegDeleteKeyValueW, RegGetValueW, RegSetKeyValueW, HKEY_CURRENT_USER, REG_SZ, RRF_RT_REG_BINARY, RRF_RT_REG_SZ,
    };

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(std::iter::once(0)).collect()
    }

    fn failed(what: &str, key: &str, name: &str, rc: u32) -> String {
        format!(r"{what} HKCU\{key}\{name}: {}", std::io::Error::from_raw_os_error(rc as i32))
    }

    fn read(key: &str, name: &str, kind: u32) -> Result<Option<Vec<u8>>, String> {
        let (k, v) = (wide(key), wide(name));
        loop {
            let mut len: u32 = 0;
            let rc = unsafe { RegGetValueW(HKEY_CURRENT_USER, k.as_ptr(), v.as_ptr(), kind, std::ptr::null_mut(), std::ptr::null_mut(), &mut len) };
            match rc {
                ERROR_SUCCESS => {}
                ERROR_FILE_NOT_FOUND => return Ok(None),
                rc => return Err(failed("reading", key, name, rc)),
            }
            let mut buf = vec![0u8; len as usize];
            let rc = unsafe {
                RegGetValueW(HKEY_CURRENT_USER, k.as_ptr(), v.as_ptr(), kind, std::ptr::null_mut(), buf.as_mut_ptr().cast(), &mut len)
            };
            match rc {
                ERROR_SUCCESS => {
                    buf.truncate(len as usize);
                    return Ok(Some(buf));
                }
                ERROR_MORE_DATA => continue,
                ERROR_FILE_NOT_FOUND => return Ok(None),
                rc => return Err(failed("reading", key, name, rc)),
            }
        }
    }

    pub fn read_string(key: &str, name: &str) -> Result<Option<String>, String> {
        Ok(read(key, name, RRF_RT_REG_SZ)?.map(|bytes| {
            let units: Vec<u16> = bytes.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
            let end = units.iter().position(|&c| c == 0).unwrap_or(units.len());
            String::from_utf16_lossy(&units[..end])
        }))
    }

    pub fn read_binary(key: &str, name: &str) -> Result<Option<Vec<u8>>, String> {
        read(key, name, RRF_RT_REG_BINARY)
    }

    pub fn write_string(key: &str, name: &str, value: &str) -> Result<(), String> {
        let (k, v, data) = (wide(key), wide(name), wide(value));
        let rc = unsafe {
            RegSetKeyValueW(HKEY_CURRENT_USER, k.as_ptr(), v.as_ptr(), REG_SZ, data.as_ptr().cast(), (data.len() * 2) as u32)
        };
        if rc == ERROR_SUCCESS {
            Ok(())
        } else {
            Err(failed("writing", key, name, rc))
        }
    }

    /// Deletes the value; one that is not there is already deleted.
    pub fn delete(key: &str, name: &str) -> Result<(), String> {
        let (k, v) = (wide(key), wide(name));
        match unsafe { RegDeleteKeyValueW(HKEY_CURRENT_USER, k.as_ptr(), v.as_ptr()) } {
            ERROR_SUCCESS | ERROR_FILE_NOT_FOUND => Ok(()),
            rc => Err(failed("deleting", key, name, rc)),
        }
    }
}

pub(crate) fn current_exe() -> Result<std::path::PathBuf, String> {
    std::env::current_exe().map_err(|e| format!("HeadStart could not find its own executable: {e}"))
}

/// The switch as the registry has it now.
#[cfg(windows)]
pub fn read() -> Result<StartupView, String> {
    let exe = current_exe()?;
    let run = registry::read_string(RUN, NAME)?;
    let approved = registry::read_binary(APPROVED, NAME)?;
    Ok(view(run.as_deref(), approved.as_deref(), &exe))
}

/// On writes the Run value for this executable and deletes Task Manager's entry, so the
/// switch it shows is on again. Off deletes both.
#[cfg(windows)]
pub fn set(on: bool) -> Result<StartupView, String> {
    if on {
        registry::write_string(RUN, NAME, &run_value(&current_exe()?))?;
    } else {
        registry::delete(RUN, NAME)?;
    }
    registry::delete(APPROVED, NAME)?;
    read()
}

/// The autostart entry Headstart writes: `headstart.desktop` in the user's autostart folder.
#[cfg(not(windows))]
fn desktop_file() -> Result<std::path::PathBuf, String> {
    let config = dirs::config_dir().ok_or("HeadStart could not find the home folder's config folder")?;
    Ok(config.join("autostart").join("headstart.desktop"))
}

/// An Exec value's argument quoted as the Desktop Entry spec asks.
#[cfg(not(windows))]
fn exec_quoted(exe: &Path) -> String {
    let mut out = String::from("\"");
    for c in exe.display().to_string().chars() {
        if matches!(c, '"' | '`' | '$' | '\\') {
            out.push('\\');
        }
        out.push(c);
    }
    out.push('"');
    out
}

/// The switch reads on when the entry starts this executable and is not hidden or turned off
/// by the desktop's own startup settings (which write Hidden=true or
/// X-GNOME-Autostart-enabled=false into the user's copy).
#[cfg(not(windows))]
fn desktop_view(text: &str, exe: &Path) -> StartupView {
    let mut exec = None;
    let mut off = false;
    for line in text.lines().map(str::trim) {
        match line.split_once('=') {
            Some(("Exec", v)) => exec = Some(v.trim().to_string()),
            Some(("Hidden", v)) if v.trim().eq_ignore_ascii_case("true") => off = true,
            Some(("X-GNOME-Autostart-enabled", v)) if v.trim().eq_ignore_ascii_case("false") => off = true,
            _ => {}
        }
    }
    let Some(exec) = exec else { return StartupView { on: false, other: None } };
    let named = run_exe(&exec).replace("\\", "");
    if Path::new(&named) != exe {
        return StartupView { on: false, other: Some(named) };
    }
    StartupView { on: !off, other: None }
}

/// The switch as the autostart entry has it now.
#[cfg(not(windows))]
pub fn read() -> Result<StartupView, String> {
    let file = desktop_file()?;
    match std::fs::read_to_string(&file) {
        Ok(text) => Ok(desktop_view(&text, &current_exe()?)),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(StartupView { on: false, other: None }),
        Err(e) => Err(format!("reading {}: {e}", file.display())),
    }
}

/// On writes the autostart entry for this executable; off deletes it.
#[cfg(not(windows))]
pub fn set(on: bool) -> Result<StartupView, String> {
    let file = desktop_file()?;
    if on {
        let exe = current_exe()?;
        let text = format!(
            "[Desktop Entry]\nType=Application\nName=HeadStart\nComment=Turns on head tracking in a running game\nExec={} {HIDDEN}\nTerminal=false\nX-GNOME-Autostart-enabled=true\n",
            exec_quoted(&exe)
        );
        let folder = file.parent().expect("the autostart file is in a folder");
        std::fs::create_dir_all(folder).map_err(|e| format!("making {}: {e}", folder.display()))?;
        std::fs::write(&file, text).map_err(|e| format!("writing {}: {e}", file.display()))?;
    } else {
        match std::fs::remove_file(&file) {
            Ok(()) => {}
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(format!("deleting {}: {e}", file.display())),
        }
    }
    read()
}

#[tauri::command]
pub fn start_with_windows(state: State<'_, App>) -> Result<StartupView, String> {
    state.ready()?;
    read()
}

#[tauri::command]
pub fn set_start_with_windows(state: State<'_, App>, on: bool) -> Result<StartupView, String> {
    state.ready()?;
    set(on)
}

#[cfg(all(test, not(windows)))]
mod linux_tests {
    use super::*;

    #[test]
    fn the_entry_reads_on_only_for_this_exe_and_not_turned_off() {
        let exe = Path::new("/opt/Headstart/headstart");
        let ours = format!("[Desktop Entry]\nExec={} --hidden\n", exec_quoted(exe));
        assert_eq!(desktop_view(&ours, exe), StartupView { on: true, other: None });
        assert!(!desktop_view(&format!("{ours}Hidden=true\n"), exe).on);
        assert!(!desktop_view(&format!("{ours}X-GNOME-Autostart-enabled=false\n"), exe).on);
        let old = "[Desktop Entry]\nExec=\"/home/x/dev/headstart\" --hidden\n";
        assert_eq!(desktop_view(old, exe), StartupView { on: false, other: Some("/home/x/dev/headstart".into()) });
    }
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn exe() -> PathBuf {
        PathBuf::from(r"C:\Program Files\Headstart\headstart.exe")
    }

    #[test]
    fn the_run_value_quotes_the_path() {
        assert_eq!(run_value(&exe()), r#""C:\Program Files\Headstart\headstart.exe" --hidden"#);
    }

    #[test]
    fn the_switch_follows_the_run_value_and_task_manager() {
        let ours = run_value(&exe());
        assert_eq!(view(None, None, &exe()), StartupView { on: false, other: None });
        assert_eq!(view(Some(&ours), None, &exe()), StartupView { on: true, other: None });
        assert_eq!(view(Some(&ours), Some(&[0x02, 0, 0, 0]), &exe()), StartupView { on: true, other: None });
        assert_eq!(view(Some(&ours), Some(&[0x03, 0, 0, 0]), &exe()), StartupView { on: false, other: None });
        let old = r#""D:\dev\headstart.exe" --hidden"#;
        assert_eq!(view(Some(old), None, &exe()), StartupView { on: false, other: Some(r"D:\dev\headstart.exe".into()) });
    }

    #[test]
    fn the_exe_is_matched_without_case_or_quotes() {
        let plain = r"c:\program files\headstart\HEADSTART.exe";
        assert!(view(Some(&format!("\"{plain}\" --hidden")), None, &exe()).on);
        let unquoted = r"C:\Headstart\headstart.exe --hidden";
        assert!(view(Some(unquoted), None, &PathBuf::from(r"C:\Headstart\headstart.exe")).on);
    }

    #[test]
    fn a_second_launch_shows_the_window_unless_it_is_a_login_start() {
        let args = |a: &[&str]| a.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert!(shows_window(&args(&[r"C:\Headstart\headstart.exe"])));
        assert!(!shows_window(&args(&[r"C:\Headstart\headstart.exe", "--hidden"])));
    }
}
