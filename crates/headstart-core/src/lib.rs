// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's engine: finds games, tells which engine each runs on, loads the head-tracking
//! backend into them and receives the tracker. The GUI and the CLI are both thin over it.

pub mod backend;
pub mod catalog;
pub mod content;
pub mod engine;
pub mod freelook;
#[cfg(target_os = "linux")]
#[path = "input_linux.rs"]
pub mod input;
pub mod game_files;
pub mod game_fov;
pub mod guard;
#[cfg(windows)]
pub mod inject;
#[cfg(target_os = "linux")]
#[path = "inject_linux.rs"]
pub mod inject;
#[cfg(target_os = "linux")]
mod inject_java;
pub mod java;
pub mod locale;
pub mod manifest;
#[cfg(windows)]
pub mod net;
#[cfg(target_os = "linux")]
#[path = "net_linux.rs"]
pub mod net;
pub mod oldmods;
pub mod package;
pub mod opentrack;
pub mod ports;
pub mod prefs;
pub mod process;
pub mod profiled;
#[cfg(target_os = "linux")]
pub mod sandbox;
pub mod scs;
#[cfg(test)]
mod shipped;
pub mod stores;
pub mod survey;
#[cfg(target_os = "linux")]
pub mod tray_host;
pub mod update;
#[cfg(target_os = "linux")]
pub mod update_linux;
#[cfg(windows)]
mod win;
#[cfg(windows)]
pub mod wine_load;
#[cfg(windows)]
pub mod window_place;

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("{what} failed: {source}")]
    Os { what: String, source: std::io::Error },
    #[error("{what}: {source}")]
    Io { what: String, source: std::io::Error },
    #[error("{dll} is already loaded in process {pid}")]
    AlreadyLoaded { pid: u32, dll: String },
    /// The load thread is still running in the game and may yet load the DLL.
    #[error("LoadLibraryW in process {pid} did not return within {secs} s")]
    LoadTimedOut { pid: u32, secs: u32 },
    /// The game runs in a Flatpak app that does not see HeadStart's folders (`sandbox::allow`).
    #[error("{app} runs this game in a Flatpak sandbox that hides HeadStart's folders from it. Run headstart-cli flatpak-allow {pid}, then close the game and {app} and start them again")]
    FlatpakClosed { app: String, pid: u32 },
    #[error("{0}")]
    Invalid(String),
}

impl Error {
    /// Windows refused what was asked of it (ERROR_ACCESS_DENIED), as it does when a program asks
    /// to read or load into one that runs as administrator and does not run as one itself.
    pub fn access_denied(&self) -> bool {
        const ERROR_ACCESS_DENIED: i32 = 5;
        cfg!(windows) && matches!(self, Error::Os { source, .. } if source.raw_os_error() == Some(ERROR_ACCESS_DENIED))
    }
}
