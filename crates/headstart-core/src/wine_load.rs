// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Windows half of loading a backend on Linux. Headstart runs natively there and knows a
//! game by its Unix process; Linux's inject (inject_linux.rs) starts headstart-cli.exe in the
//! game's own Wine session, as `headstart-cli wine-load`, and this finds the game among the
//! session's processes and loads the backend into it with `inject`, as on Windows.

use std::path::PathBuf;

use windows_sys::Win32::Foundation::GetLastError;
use windows_sys::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows_sys::Win32::System::Memory::{GetProcessHeap, HeapFree};

use crate::win::{from_wide, wide};
use crate::{inject, process, Error};

/// A game the way Headstart on Linux names it: its executable's Unix path, as the game's mount
/// namespace has it, and when it started, as FILETIME ticks.
pub struct Game<'a> {
    pub exe: &'a str,
    pub started: u64,
}

fn kernel32_export(name: &std::ffi::CStr) -> Option<unsafe extern "system" fn() -> isize> {
    let kernel32 = wide("kernel32.dll");
    unsafe { GetProcAddress(GetModuleHandleW(kernel32.as_ptr()), name.as_ptr() as *const u8) }
}

fn not_wine() -> Error {
    Error::Invalid("wine-load runs under Wine only: kernel32 has no wine_get_unix_file_name".into())
}

/// A Windows path's Unix path, as Wine gives it.
fn unix_of(windows: &str) -> Result<Option<String>, Error> {
    let f = kernel32_export(c"wine_get_unix_file_name").ok_or_else(not_wine)?;
    let f: unsafe extern "C" fn(*const u16) -> *mut i8 = unsafe { std::mem::transmute(f) };
    let path = wide(windows);
    let out = unsafe { f(path.as_ptr()) };
    if out.is_null() {
        return Ok(None);
    }
    let unix = unsafe { std::ffi::CStr::from_ptr(out) }.to_string_lossy().into_owned();
    unsafe { HeapFree(GetProcessHeap(), 0, out as *const _) };
    Ok(Some(unix))
}

/// A Unix path's Windows path, as Wine gives it.
fn dos_of(unix: &str) -> Result<Option<PathBuf>, Error> {
    let f = kernel32_export(c"wine_get_dos_file_name").ok_or_else(not_wine)?;
    let f: unsafe extern "C" fn(*const i8) -> *mut u16 = unsafe { std::mem::transmute(f) };
    let path = std::ffi::CString::new(unix).map_err(|_| Error::Invalid(format!("{unix} holds a NUL")))?;
    let out = unsafe { f(path.as_ptr()) };
    if out.is_null() {
        return Ok(None);
    }
    let len = (0..).take_while(|&i| unsafe { *out.add(i) } != 0).count();
    let dos = from_wide(unsafe { std::slice::from_raw_parts(out, len) });
    unsafe { HeapFree(GetProcessHeap(), 0, out as *const _) };
    Ok(Some(PathBuf::from(dos)))
}

/// The Windows process id of `game` in this Wine session: the process whose executable is
/// the game's, the one that started nearest the game's start where there are several.
pub fn find(game: &Game) -> Result<u32, Error> {
    let own = std::process::id();
    let mut found: Vec<(u32, u64)> = Vec::new();
    for (pid, _) in process::list_all()? {
        if pid == own {
            continue;
        }
        let Ok(exe) = process::exe_path(pid) else { continue };
        if unix_of(&exe.to_string_lossy())?.as_deref() == Some(game.exe) {
            found.push((pid, process::started(pid).unwrap_or(0)));
        }
    }
    found
        .into_iter()
        .min_by_key(|(_, started)| started.abs_diff(game.started))
        .map(|(pid, _)| pid)
        .ok_or_else(|| Error::Invalid(format!("no process in this Wine session runs {}", game.exe)))
}

/// Loads the backend at `dll`, a Unix path this process reads, into `game`, which loads it
/// from `load_as`, the Windows path the game sees it by. Returns the game's Windows id.
pub fn load(game: &Game, dll: &str, load_as: &str) -> Result<u32, Error> {
    let pid = find(game)?;
    let dll = dos_of(dll)?.ok_or_else(|| Error::Invalid(format!("Wine gives no Windows path for {dll} (error {})", unsafe { GetLastError() })))?;
    inject::inject_as(pid, &dll, load_as)?;
    Ok(pid)
}
