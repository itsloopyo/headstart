// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the guard reads on Linux: the game's modules and parent, and the processes running
//! around it. A Windows game's anti-cheat under Proton runs in its process and as Wine
//! programs beside it, which the module and process lists show; Linux has none of the Windows
//! kernel drivers or services the Windows guard also reads, so those lists stay empty.

use std::path::PathBuf;

use super::{Around, Facts, Parent, ServiceState, SERVICES};
use crate::process;
use crate::Error;

/// The parent's id of `pid`, from /proc.
fn parent_id(pid: u32) -> Result<u32, Error> {
    let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).map_err(|_| Error::Invalid(format!("process {pid} is not running")))?;
    let close = stat.rfind(')').ok_or_else(|| Error::Invalid(format!("/proc/{pid}/stat has no command name")))?;
    // state, then ppid.
    stat[close + 1..]
        .split_whitespace()
        .nth(1)
        .and_then(|p| p.parse().ok())
        .ok_or_else(|| Error::Invalid(format!("/proc/{pid}/stat gives no parent")))
}

/// The process that started `pid`: a Wine program by its executable, any other by its own.
/// One started after the game holds a reused id and is no parent.
fn parent(pid: u32) -> Result<Parent, Error> {
    let child_started = process::started(pid)?;
    let ppid = parent_id(pid)?;
    let Ok(started) = process::started(ppid) else { return Ok(Parent::Gone) };
    if started > child_started {
        return Ok(Parent::Gone);
    }
    let exe = process::exe_path(ppid)
        .or_else(|_| std::fs::read_link(format!("/proc/{ppid}/exe")).map_err(|e| Error::Io { what: format!("reading the program of process {ppid}"), source: e }))
        .unwrap_or_else(|_| PathBuf::from(format!("process {ppid}")));
    Ok(Parent::Running { pid: ppid, exe })
}

/// What runs on the machine, read now.
pub fn around() -> Result<Around, Error> {
    Ok(Around {
        processes: process::list_all()?.into_iter().map(|p| p.1).collect(),
        drivers: Vec::new(),
        services: SERVICES.iter().map(|(name, _)| (*name, ServiceState::NotInstalled)).collect(),
    })
}

/// The game's modules. A list that does not hold the game's own executable was not read.
fn modules(pid: u32) -> Result<Vec<String>, Error> {
    let exe = process::exe_path(pid)?;
    let name = exe.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let modules = process::module_names(pid)?;
    if !modules.iter().any(|m| m.eq_ignore_ascii_case(&name)) {
        return Err(Error::Invalid(format!("the module list of process {pid} came back without {name}, so it was not read whole")));
    }
    Ok(modules)
}

/// Everything `problem` reads about the game in `pid`.
pub fn facts(pid: u32) -> Result<Facts, Error> {
    Ok(Facts { modules: modules(pid)?, parent: parent(pid)?, around: around()? })
}

/// The game's modules and what runs around it, for a game already loaded into.
pub fn loaded(pid: u32) -> Result<(Vec<String>, Around), Error> {
    Ok((modules(pid)?, around()?))
}
