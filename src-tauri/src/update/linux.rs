// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Linux side of Headstart updating itself. A copy from the .tar.gz replaces its own folder.
//! One from the .deb or the .rpm is replaced by apt or dnf, as root, so the player is asked for a password. Either
//! way this process then becomes the new Headstart.

use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;

use headstart_core::game_files::Known;
use headstart_core::locale::Msg;
use headstart_core::package::{AppEntry, AppRelease, Catalog};
use headstart_core::update_linux::System;
use headstart_core::{msg, process, update, update_linux};
use tauri::AppHandle;

use super::Stopped;
use crate::{applog, startup};

/// Where the .deb and the .rpm put Headstart.
const SYSTEM_EXE: &str = "/usr/bin/headstart";
/// As com.cameraunlock.desktop.policy names it.
const SYSTEM_HELPER: &str = "/usr/lib/Headstart/bin/headstart-cli";

/// How this Headstart was put here.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Installed {
    /// From the .deb or the .rpm.
    System(System),
    /// Unpacked from the .tar.gz, into this folder.
    Unpacked(PathBuf),
}

impl Installed {
    /// A release build from the .deb or the .rpm, or in the .tar.gz's folder as it was unpacked.
    pub fn find() -> Result<Option<Installed>, String> {
        if cfg!(debug_assertions) {
            return Ok(None);
        }
        let exe = startup::current_exe()?;
        if exe == Path::new(SYSTEM_EXE) {
            return Ok(System::find().map(Installed::System));
        }
        Ok(update_linux::unpacked_root(&exe).map(Installed::Unpacked))
    }

    pub fn entry<'a>(&self, catalog: &'a Catalog) -> Option<&'a AppEntry> {
        match self {
            Installed::System(System::Deb) => catalog.app_deb.as_ref(),
            Installed::System(System::Rpm) => catalog.app_rpm.as_ref(),
            Installed::Unpacked(_) => catalog.app_tar.as_ref(),
        }
    }

    pub fn asks_password(&self) -> bool {
        matches!(self, Installed::System(_))
    }

    /// Deletes the copy the last update replaced.
    pub fn tidy(&self) -> Result<(), Msg> {
        match self {
            Installed::System(_) => Ok(()),
            Installed::Unpacked(root) => update_linux::clear_beside(root).map_err(Msg::from),
        }
    }

    /// Puts the checked package at `package` in and becomes the Headstart it installed, so this
    /// returns only when that did not happen: with why.
    pub fn install(&self, app: &AppHandle, dir: &Path, package: &Path, app_release: &AppRelease, hidden: bool, before: impl FnOnce()) -> Stopped {
        let version = &app_release.version;
        let unfinished = format!("the install of HeadStart {version} was started and did not finish");
        // Marked first, as on Windows: one that goes wrong is not tried again by every start.
        let why = match update::verify(package, app_release).and_then(|()| update::mark_failed(dir, version, &unfinished)) {
            Err(e) => return Stopped::Failed(e.into()),
            Ok(()) => match self {
                Installed::System(_) => install_system(package).map(|()| {
                    before();
                    Msg::from(become_new(app, Path::new(SYSTEM_EXE), Path::new("/"), hidden))
                }),
                Installed::Unpacked(root) => update_linux::unpack(package, root, version).map_err(Msg::from).and_then(|()| {
                    before();
                    update_linux::exchange(root)?;
                    let why = become_new(app, &root.join("bin/headstart"), root, hidden);
                    update_linux::exchange(root).map_err(|e| format!("{why}; and {e}"))?;
                    Ok(why.into())
                }),
            },
        };
        let why = why.unwrap_or_else(|e| e);
        applog::line(&format!("update: HeadStart {version} was not installed: {why}"));
        if let Err(e) = update::mark_failed(dir, version, &why.to_string()) {
            return Stopped::Failed(format!("{why}; and {e}").into());
        }
        Stopped::Failed(why)
    }
}

/// Runs `exe` in place of this process, and returns why it could not.
fn become_new(app: &AppHandle, exe: &Path, folder: &Path, hidden: bool) -> String {
    applog::line("update: installed, starting the new HeadStart");
    // Or the new one finds this one's name still taken, and quits as a second Headstart.
    tauri_plugin_single_instance::destroy(app);
    let mut command = Command::new(exe);
    command.current_dir(folder);
    if hidden {
        command.arg(startup::HIDDEN);
    }
    format!("starting {}: {}", exe.display(), command.exec())
}

fn install_system(package: &Path) -> Result<(), Msg> {
    let catalog = Known::from_os().map_err(|e| e.to_string())?.catalog();
    let out = Command::new("pkexec")
        .args(["--disable-internal-agent", SYSTEM_HELPER, "install-update"])
        .args([&catalog, package])
        .output()
        .map_err(|e| msg!("update.error.no_prompt").because(e))?;
    let said = String::from_utf8_lossy(&out.stderr).trim().to_string();
    match out.status.code() {
        Some(0) => Ok(()),
        Some(126) => Err(msg!("update.error.prompt_closed")),
        Some(127) => Err(msg!("update.error.not_allowed").because(said)),
        _ => Err(said.into()),
    }
}

/// A running game with one of Headstart's backends loaded. Every process is looked at, not only
/// those with an X11 window: a game can draw straight to Wayland.
pub fn game_with_backend() -> Result<Option<String>, String> {
    // A process that cannot be read, or is no game, is passed over.
    let all = process::list_all().map_err(|e| e.to_string())?;
    Ok(all.into_iter().find(|(pid, _)| matches!(process::backend_module(*pid), Ok(Some(_)))).map(|(_, name)| name.trim_end_matches(".exe").to_string()))
}
