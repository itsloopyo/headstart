// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Running processes with a window, and the evidence about one that `engine::identify`
//! reads. On Windows, every process; on Linux, the Windows programs Wine and Proton run,
//! by their Unix process ids (`linux.rs`).

use std::path::PathBuf;
use std::time::{Duration, SystemTime};

use serde::Serialize;

use crate::Error;

mod eos;
#[cfg(target_os = "linux")]
pub(crate) mod linux;
mod probe;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
pub use linux::*;
pub use probe::{probe, probe_file};
#[cfg(windows)]
pub use windows::*;

/// The Unix epoch as `started` counts, in 100 ns ticks since 1601.
const UNIX_EPOCH_TICKS: u64 = 116_444_736_000_000_000;

/// How long ago the process started, to about a second. One that started later than the clock now
/// says, as after the clock was set back, counts as old.
pub fn age(pid: u32) -> Result<Duration, Error> {
    let began = Duration::from_nanos((started(pid)? - UNIX_EPOCH_TICKS) * 100);
    let now = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH).expect("the clock is past 1970");
    Ok(now.checked_sub(began).unwrap_or(Duration::MAX))
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct WindowedProcess {
    pub pid: u32,
    pub name: String,
    pub title: String,
    /// `None` when the process does not let this one read its image path (usually
    /// one running elevated).
    pub exe_path: Option<String>,
    /// No window of it was found on this display, only that it runs. Never so on Windows.
    pub window_unseen: bool,
}

/// Whether a module's file name is a Headstart backend's: every one's DLL is named
/// `UniversalHeadTracking.<engine>.dll`.
pub fn is_backend(module: &str) -> bool {
    module.to_ascii_lowercase().starts_with("universalheadtracking.")
}

/// The path of the Headstart backend loaded in a process, if one is, whichever it is.
pub fn loaded_backend(pid: u32) -> Result<Option<PathBuf>, Error> {
    match backend_module(pid)? {
        Some(name) => module_path(pid, &name),
        None => Ok(None),
    }
}

/// What a running process can say about itself, for profiles that pick their game by it.
pub struct Live(pub u32);

impl crate::profiled::ProcessFacts for Live {
    fn arguments(&self) -> Result<Vec<String>, Error> {
        crate::java::arguments_of(self.0)
    }

    fn module_path(&self, name: &str) -> Result<Option<PathBuf>, Error> {
        module_path(self.0, name)
    }
}
