// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Running processes with a window, and the evidence about one that `engine::identify`
//! reads. On Windows, every process; on Linux, the Windows programs Wine and Proton run,
//! by their Unix process ids (`linux.rs`).

use std::path::PathBuf;

use serde::Serialize;

use crate::Error;

mod eos;
#[cfg(target_os = "linux")]
mod linux;
mod probe;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
pub use linux::*;
pub use probe::{probe, probe_file};
#[cfg(windows)]
pub use windows::*;

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct WindowedProcess {
    pub pid: u32,
    pub name: String,
    pub title: String,
    /// `None` when the process does not let this one read its image path (usually
    /// one running elevated).
    pub exe_path: Option<String>,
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
