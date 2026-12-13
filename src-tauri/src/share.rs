// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart Camera: the running webcam's picture, for other apps to pick as a camera of its own
//! (`[webcam] share`). The session publishes it; this has headstart-cli set the camera up, as
//! administrator or root, the first time the player turns it on, and says how it is doing.

use std::path::Path;

use headstart_camera::share::{State, Why};
use headstart_core::locale::Msg;
use headstart_core::msg;
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::webcam::{self, WebcamView};
use crate::App;

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum ShareView {
    Off,
    /// On, with no webcam running to share.
    Waiting,
    Starting,
    Ready,
    Viewing,
    Failed { reason: Msg },
}

impl ShareView {
    pub fn of(on: bool, running: Option<&State>) -> ShareView {
        match running {
            _ if !on => ShareView::Off,
            None => ShareView::Waiting,
            Some(State::Off | State::Starting) => ShareView::Starting,
            Some(State::Ready) => ShareView::Ready,
            Some(State::Viewing) => ShareView::Viewing,
            Some(State::Failed(why)) => ShareView::Failed { reason: reason(why) },
        }
    }
}

fn reason(why: &Why) -> Msg {
    match why {
        Why::OldWindows => msg!("webcam.share.error.old_windows"),
        Why::NotSetUp => msg!("webcam.share.error.not_set_up"),
        Why::OldModule(_) => no_module(),
        Why::InUse => msg!("webcam.share.error.in_use"),
        Why::Denied(text) if cfg!(windows) => msg!("webcam.share.error.denied_windows").because(text),
        Why::Denied(text) => msg!("webcam.share.error.denied_linux").because(text),
        Why::Other(text) => text.clone().into(),
    }
}

/// What to install, for a Linux with no v4l2loopback or one too old.
#[cfg(target_os = "linux")]
fn no_module() -> Msg {
    match headstart_camera::linux::setup::how_to_get_it() {
        Some(command) if command.contains("akmod") => msg!("webcam.share.error.no_module_rpm_fusion", command = command),
        Some(command) => msg!("webcam.share.error.no_module_command", command = command),
        None => msg!("webcam.share.error.no_module"),
    }
}

#[cfg(windows)]
fn no_module() -> Msg {
    unreachable!("only Linux has v4l2loopback")
}

/// HeadStart Camera with no webcam running: black, so an app opened first can pick it and has the
/// webcam's picture once there is one. OBS never looks again for a camera that was missing when it
/// started. (On Windows the camera comes and goes with the session.)
#[cfg(target_os = "linux")]
pub mod idle {
    use std::path::PathBuf;
    use std::sync::Arc;

    use headstart_camera::share::{Share, State, Why};

    static IDLE: parking_lot::Mutex<Option<Share>> = parking_lot::Mutex::new(None);
    /// As last read or written.
    static LAST: parking_lot::Mutex<Option<Format>> = parking_lot::Mutex::new(None);

    /// The size and rate it has. An app that shows it keeps it at them, so they are those of the
    /// webcam last shared.
    #[derive(Debug, Clone, Copy, PartialEq, serde::Serialize, serde::Deserialize)]
    pub struct Format {
        pub width: u32,
        pub height: u32,
        pub fps: f64,
    }

    const USUAL: Format = Format { width: 1280, height: 720, fps: 30.0 };

    fn path() -> Result<PathBuf, String> {
        Ok(crate::settings::dir()?.join("shared-camera.json"))
    }

    fn last() -> Format {
        *LAST.lock().get_or_insert_with(read)
    }

    fn read() -> Format {
        path().ok().and_then(|p| std::fs::read(p).ok()).and_then(|f| serde_json::from_slice(&f).ok()).unwrap_or(USUAL)
    }

    pub fn remember(format: Format) {
        if last() == format {
            return;
        }
        *LAST.lock() = Some(format);
        let written = path().and_then(|p| std::fs::write(p, serde_json::to_vec(&format).expect("three numbers")).map_err(|e| e.to_string()));
        if let Err(e) = written {
            crate::applog::line(&format!("the shared camera's size was not kept: {e}"));
        }
    }

    pub fn start() {
        let mut idle = IDLE.lock();
        if idle.is_none() {
            let mut share = Share::new(Arc::new(|line: &str| crate::applog::line_when_changed("shared camera", line)));
            let f = last();
            share.start(f.width, f.height, f.fps);
            *idle = Some(share);
        }
    }

    /// Returns once the camera is free for a session, which is then its one producer.
    pub fn stop() {
        let share = IDLE.lock().take();
        drop(share);
    }

    pub fn failure() -> Option<Why> {
        match IDLE.lock().as_ref()?.state() {
            State::Failed(why) => Some(why),
            _ => None,
        }
    }
}

/// Sets the camera up if it is not, which asks for an administrator's permission or password,
/// and has a running session that could not share its picture try again.
#[tauri::command]
pub async fn set_up_shared_camera(app: AppHandle) -> Result<WebcamView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        state.ready()?;
        if needs_setup()? {
            crate::applog::line("setting HeadStart Camera up");
            let result = set_up(&app);
            match &result {
                Ok(()) => crate::applog::line("HeadStart Camera is set up"),
                Err(e) => crate::applog::line(&format!("HeadStart Camera was not set up: {e}")),
            }
            result?;
        }
        #[cfg(target_os = "linux")]
        idle::stop();
        webcam::share_again(&state);
        Ok(webcam::view(&state)?)
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(target_os = "linux")]
fn needs_setup() -> Result<bool, Msg> {
    use headstart_camera::linux::setup::{check, Setup};
    match check().map_err(|e| msg!("webcam.share.error.setup").because(e))? {
        Setup::Ready => Ok(false),
        Setup::Needed => Ok(true),
        Setup::NoModule | Setup::OldModule(_) => Err(no_module()),
    }
}

#[cfg(windows)]
fn needs_setup() -> Result<bool, Msg> {
    use headstart_camera::windows::{setup, supported};
    if !supported() {
        return Err(reason(&Why::OldWindows));
    }
    Ok(setup::check().map_err(|e| msg!("webcam.share.error.setup").because(e))? != setup::Setup::Ready)
}

#[cfg(target_os = "linux")]
fn set_up(app: &AppHandle) -> Result<(), Msg> {
    // /usr/lib/Headstart/bin from a package, which has a polkit action saying what it is for.
    let cli = app.path().resolve("bin/headstart-cli", tauri::path::BaseDirectory::Resource).map_err(|e| e.to_string())?;
    run(&cli)
}

#[cfg(target_os = "linux")]
fn run(cli: &Path) -> Result<(), Msg> {
    let out = std::process::Command::new("pkexec")
        .arg("--disable-internal-agent")
        .arg(cli)
        .arg("camera-install")
        .output()
        .map_err(|e| msg!("update.error.no_prompt").because(e))?;
    let said = String::from_utf8_lossy(&out.stderr).trim().to_string();
    match out.status.code() {
        Some(0) => Ok(()),
        Some(126) => Err(msg!("webcam.share.error.prompt_closed")),
        Some(127) => Err(msg!("update.error.not_allowed").because(said)),
        _ => Err(msg!("webcam.share.error.setup").because(said)),
    }
}

#[cfg(windows)]
fn set_up(app: &AppHandle) -> Result<(), Msg> {
    let cli = app.path().resolve("headstart-cli.exe", tauri::path::BaseDirectory::Resource).map_err(|e| e.to_string())?;
    run(&cli)
}

/// Runs `cli camera-install` as administrator, and waits for it.
#[cfg(windows)]
fn run(cli: &Path) -> Result<(), Msg> {
    use windows_sys::Win32::Foundation::ERROR_CANCELLED;

    let code = crate::elevate::run(cli, "camera-install");
    match code {
        Ok(0) => Ok(()),
        Ok(code) => Err(msg!("webcam.share.error.setup")
            .because(headstart_camera::windows::setup::last_failure().unwrap_or_else(|| format!("{} ended with {code}", cli.display())))),
        Err(e) if e.raw_os_error() == Some(ERROR_CANCELLED as i32) => Err(msg!("webcam.share.error.prompt_closed")),
        Err(e) => Err(msg!("webcam.share.error.setup").because(e)),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_switch_says_what_other_apps_can_see() {
        assert_eq!(ShareView::of(false, Some(&State::Ready)), ShareView::Off, "turned off, with the session yet to take the camera away");
        assert_eq!(ShareView::of(true, None), ShareView::Waiting);
        assert_eq!(ShareView::of(true, Some(&State::Off)), ShareView::Starting);
        assert_eq!(ShareView::of(true, Some(&State::Viewing)), ShareView::Viewing);
    }

    #[test]
    fn a_camera_that_cannot_be_shared_says_why_and_what_to_do() {
        let said = |why| match ShareView::of(true, Some(&State::Failed(why))) {
            ShareView::Failed { reason } => reason.to_string(),
            other => panic!("{other:?}"),
        };
        assert!(said(Why::OldWindows).contains("Windows 11"));
        assert!(said(Why::NotSetUp).contains("Try again"));
        assert!(said(Why::Denied("access denied".into())).contains("access denied"));
        assert!(said(Why::InUse).contains("HeadStart Camera"));
    }
}
