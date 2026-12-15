// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Windows side of Headstart updating itself: running the installer, which ends this
//! Headstart and starts the new one. When it gives up instead, this Headstart is still running,
//! reads why from its exit code and carries on.

use std::path::Path;

use headstart_core::locale::Msg;
use headstart_core::package::{AppEntries, AppEntry, AppRelease};
use headstart_core::{msg, process, update};
use tauri::AppHandle;

use super::{Game, Stopped};
use crate::{applog, startup};

/// Where Tauri's installer records the folder it installed into, in its default value.
const INSTALL_KEY: &str = r"Software\itsloopyo\Headstart";

/// Whether `exe` is in the folder the installer registered as `installed`.
fn in_install_folder(exe: &Path, installed: Option<&str>) -> bool {
    let (Some(dir), Some(installed)) = (exe.parent(), installed) else { return false };
    let trimmed = |s: &str| s.trim_end_matches(['\\', '/']).to_lowercase();
    trimmed(&dir.display().to_string()) == trimmed(installed)
}

/// A Headstart the installer put here: a release build running from the folder it registered.
/// The installer writes to that folder wherever the Headstart that ran it lives, so a build run
/// from anywhere else would be ended and never replaced.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Installed;

impl Installed {
    pub fn find() -> Result<Option<Installed>, String> {
        if cfg!(debug_assertions) {
            return Ok(None);
        }
        let exe = startup::current_exe()?;
        Ok(in_install_folder(&exe, startup::registry::read_string(INSTALL_KEY, "")?.as_deref()).then_some(Installed))
    }

    pub fn entry<'a>(&self, named: &'a AppEntries) -> Option<&'a AppEntry> {
        named.exe.as_ref()
    }

    pub fn asks_password(&self) -> bool {
        false
    }

    /// Puts right what an installer that stopped part way left, or says it cannot be.
    pub fn tidy(&self) -> Result<(), Msg> {
        put_backend_back()?;
        let exe = startup::current_exe()?;
        // The installer's hooks leave backend.old beside the exe only when an install did not finish.
        if exe.parent().is_some_and(|d| d.join("backend.old").exists()) {
            return Err(msg!("update.error.unfinished"));
        }
        Ok(())
    }

    /// Runs `installer` and waits on it, calling `before` once nothing stands in its way. The
    /// installer ends this process when it goes ahead, so this returns only when it did not:
    /// with why.
    pub fn install(&self, _app: &AppHandle, dir: &Path, installer: &Path, app_release: &AppRelease, hidden: bool, before: impl FnOnce()) -> Stopped {
        let version = &app_release.version;
        // Held open with only reads shared from before the check until the installer has started,
        // so the file that runs is the one that was checked: nothing can write, replace or rename it
        // in between.
        let held = {
            use std::os::windows::fs::OpenOptionsExt;
            const FILE_SHARE_READ: u32 = 1;
            match std::fs::OpenOptions::new().read(true).share_mode(FILE_SHARE_READ).open(installer) {
                Ok(file) => file,
                Err(e) => return Stopped::Failed(format!("opening {}: {e}", installer.display()).into()),
            }
        };
        if let Err(e) = update::verify(installer, app_release) {
            return Stopped::Failed(e.into());
        }
        // Marked before the installer runs: one that ends this Headstart and then fails, or
        // installs some other version, must not be run again by every start after it. The start
        // of the version it names clears the mark.
        let unfinished = format!("the installer of HeadStart {version} was started and did not install it");
        if let Err(e) = update::mark_failed(dir, version, &unfinished) {
            return Stopped::Failed(e.into());
        }
        before();
        let mut command = std::process::Command::new(installer);
        // Passive shows the installer's progress and closes it when done: Headstart has no window
        // while it installs, and with none on screen an update reads as Headstart not starting.
        // A start that keeps Headstart in the tray installs with nothing shown.
        command.args([if hidden { "/S" } else { "/P" }, "/UPDATE", "/R"]);
        if hidden {
            // What follows /ARGS is all the installer passes to the Headstart it starts.
            command.args(["/ARGS", startup::HIDDEN]);
        }
        let mut child = match command.spawn() {
            Ok(child) => child,
            Err(e) => {
                // The mark says it was started; it was not, and the next start shows why.
                let why = msg!("update.error.not_started", version = version).because(format!("{}: {e}", installer.display()));
                applog::line(&format!("update: {why}"));
                return Stopped::Failed(match update::mark_failed(dir, version, &why.to_string()) {
                    Ok(()) => why,
                    Err(e) => also(why, e),
                });
            }
        };
        drop(held);
        applog::line(&format!("update: the installer of HeadStart {version} was started"));
        let why = match child.wait() {
            // The codes installer-hooks.nsh exits with when it stops before closing Headstart.
            Ok(status) if status.code() == Some(3) => msg!("update.error.backend_in_use", version = version),
            Ok(status) if status.code() == Some(4) => msg!("update.error.cli_in_use", version = version),
            Ok(status) => msg!("update.error.installer_stopped", version = version).because(status),
            Err(e) => msg!("update.error.installer_stopped", version = version).because(e),
        };
        applog::line(&format!("update: {why}"));
        let why = match put_backend_back() {
            Ok(()) => why,
            Err(e) => also(why, e),
        };
        Stopped::Failed(match update::mark_failed(dir, version, &why.to_string()) {
            Ok(()) => why,
            Err(e) => also(why, e),
        })
    }
}

/// `why`, with another thing that went wrong after it.
fn also(why: Msg, more: impl ToString) -> Msg {
    let detail = why.detail.iter().cloned().chain([more.to_string()]).collect::<Vec<_>>().join("; ");
    why.because(detail)
}

/// The installer tries that it can move `backend\` by moving it to `backend.uninstall-check`
/// and back, while this Headstart is still running. One that stopped between the two left
/// Headstart no backend: this moves it back.
fn put_backend_back() -> Result<(), String> {
    let exe = startup::current_exe()?;
    let dir = exe.parent().ok_or_else(|| format!("{} is in no folder", exe.display()))?;
    let (backend, moved) = (dir.join("backend"), dir.join("backend.uninstall-check"));
    if backend.exists() || !moved.exists() {
        return Ok(());
    }
    std::fs::rename(&moved, &backend).map_err(|e| format!("moving {} back to {}: {e}", moved.display(), backend.display()))?;
    applog::line(&format!("update: moved {} back to {}, where an installer's check left it", moved.display(), backend.display()));
    Ok(())
}

/// A running game with one of Headstart's backends loaded, by its window's title or its name.
pub fn game_with_backend() -> Result<Option<Game>, String> {
    for w in process::list_windowed().map_err(|e| e.to_string())? {
        // A process that cannot be read (one running elevated, one that just closed) is passed
        // over: Headstart loads a backend into no process it cannot open.
        if let Ok(Some(_)) = process::backend_module(w.pid) {
            return Ok(Some(Game { pid: w.pid, name: if w.title.is_empty() { w.name } else { w.title } }));
        }
    }
    Ok(None)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_copy_in_the_registered_install_folder_updates_itself() {
        let exe = Path::new(r"C:\Users\p\AppData\Local\Headstart\headstart.exe");
        assert!(in_install_folder(exe, Some(r"C:\Users\p\AppData\Local\Headstart")));
        assert!(in_install_folder(exe, Some(r"c:\users\p\appdata\local\headstart\")));
        assert!(!in_install_folder(exe, None));
        assert!(!in_install_folder(Path::new(r"C:\repo\target\release\headstart.exe"), Some(r"C:\Users\p\AppData\Local\Headstart")));
        assert!(!in_install_folder(exe, Some(r"C:\Users\p\AppData\Local\Headstart2")));
    }
}
