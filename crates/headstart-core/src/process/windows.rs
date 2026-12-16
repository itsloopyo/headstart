// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The `process` functions on Windows.

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::os::windows::ffi::OsStringExt;
use std::path::{Path, PathBuf};

use windows_sys::core::BOOL;
use windows_sys::Win32::Foundation::{
    GetLastError, ERROR_ACCESS_DENIED, ERROR_BAD_LENGTH, ERROR_GEN_FAILURE, ERROR_INVALID_PARAMETER, ERROR_NO_MORE_FILES, HANDLE, HMODULE, HWND, INVALID_HANDLE_VALUE, LPARAM, WAIT_OBJECT_0,
    WAIT_TIMEOUT,
};
use windows_sys::Win32::System::Diagnostics::ToolHelp::{
    CreateToolhelp32Snapshot, Module32FirstW, Module32NextW, Process32FirstW, Process32NextW, MODULEENTRY32W, PROCESSENTRY32W, TH32CS_SNAPMODULE,
    TH32CS_SNAPMODULE32, TH32CS_SNAPPROCESS,
};
use windows_sys::Win32::System::ProcessStatus::K32GetModuleFileNameExW;
use windows_sys::Win32::System::Threading::{
    IsWow64Process2, OpenProcess, QueryFullProcessImageNameW, TerminateProcess, WaitForSingleObject, PROCESS_QUERY_LIMITED_INFORMATION,
    PROCESS_QUERY_INFORMATION, PROCESS_SYNCHRONIZE, PROCESS_TERMINATE, PROCESS_VM_READ,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GetForegroundWindow, GetWindow, GetWindowTextLengthW, GetWindowTextW, GetWindowThreadProcessId, IsWindowVisible, PostMessageW,
    GW_OWNER, WM_CLOSE,
};

use super::WindowedProcess;
use crate::win::{from_wide, os_error, Handle};
use crate::Error;

/// Opens a process for what it lets any other process read of it.
pub(crate) fn open_limited(pid: u32) -> Result<Handle, Error> {
    let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
    if process.is_null() {
        return Err(os_error(format!("OpenProcess({pid})")));
    }
    Ok(Handle(process))
}

/// The full path of a process's executable.
pub fn exe_path(pid: u32) -> Result<PathBuf, Error> {
    image_of(&open_limited(pid)?, pid)
}

/// `exe_path` of a process already open.
pub(crate) fn image_of(process: &Handle, pid: u32) -> Result<PathBuf, Error> {
    let mut buf = vec![0u16; 32768];
    let mut len = buf.len() as u32;
    if unsafe { QueryFullProcessImageNameW(process.0, 0, buf.as_mut_ptr(), &mut len) } == 0 {
        return Err(os_error(format!("QueryFullProcessImageNameW({pid})")));
    }
    Ok(PathBuf::from(String::from_utf16_lossy(&buf[..len as usize])))
}

/// The id the process's backend names its files by. On Linux a sandbox can have ids of its own.
pub fn file_pid(pid: u32) -> Result<u32, Error> {
    Ok(pid)
}

/// When the process started, as a FILETIME in 100 ns ticks: with the id, it names one process,
/// where the id alone can be reused once the process exits.
pub fn started(pid: u32) -> Result<u64, Error> {
    started_of(&open_limited(pid)?, pid)
}

/// `started` of a process already open.
pub(crate) fn started_of(process: &Handle, pid: u32) -> Result<u64, Error> {
    use windows_sys::Win32::Foundation::FILETIME;
    use windows_sys::Win32::System::Threading::GetProcessTimes;
    let zero = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
    let (mut creation, mut exit, mut kernel, mut user) = (zero, zero, zero, zero);
    if unsafe { GetProcessTimes(process.0, &mut creation, &mut exit, &mut kernel, &mut user) } == 0 {
        return Err(os_error(format!("GetProcessTimes({pid})")));
    }
    Ok((u64::from(creation.dwHighDateTime) << 32) | u64::from(creation.dwLowDateTime))
}

/// Whether `pid` is a 32-bit process running under WOW64.
pub fn is_x86(pid: u32) -> Result<bool, Error> {
    let process = open_limited(pid)?;
    let (mut machine, mut native) = (0u16, 0u16);
    if unsafe { IsWow64Process2(process.0, &mut machine, &mut native) } == 0 {
        return Err(os_error(format!("IsWow64Process2({pid})")));
    }
    // IMAGE_FILE_MACHINE_UNKNOWN: not under WOW64, so native 64-bit.
    Ok(machine != 0)
}

unsafe extern "system" fn collect_window(hwnd: HWND, lparam: LPARAM) -> BOOL {
    let out = &mut *(lparam as *mut BTreeMap<u32, String>);
    if IsWindowVisible(hwnd) == 0 || !GetWindow(hwnd, GW_OWNER).is_null() {
        return 1;
    }
    let len = GetWindowTextLengthW(hwnd);
    if len <= 0 {
        return 1;
    }
    let mut buf = vec![0u16; len as usize + 1];
    GetWindowTextW(hwnd, buf.as_mut_ptr(), buf.len() as i32);
    let mut pid = 0u32;
    GetWindowThreadProcessId(hwnd, &mut pid);
    out.entry(pid).or_insert_with(|| from_wide(&buf));
    1
}

/// Processes owning a visible, unowned top-level window with a title: the ones a
/// person could be playing. Sorted by name.
pub fn list_windowed() -> Result<Vec<WindowedProcess>, Error> {
    let mut titles: BTreeMap<u32, String> = BTreeMap::new();
    if unsafe { EnumWindows(Some(collect_window), &mut titles as *mut _ as LPARAM) } == 0 {
        return Err(os_error("EnumWindows"));
    }
    let own = std::process::id();
    let mut out: Vec<WindowedProcess> = titles
        .into_iter()
        .filter(|(pid, _)| *pid != own)
        .map(|(pid, title)| {
            let path = exe_path(pid).ok();
            let name = path
                .as_deref()
                .and_then(|p| p.file_stem())
                .map(|s| s.to_string_lossy().into_owned())
                .unwrap_or_else(|| format!("pid {pid}"));
            WindowedProcess { pid, name, title, exe_path: path.map(|p| p.display().to_string()), window_unseen: false }
        })
        .collect();
    out.sort_by_cached_key(|p| p.name.to_ascii_lowercase());
    Ok(out)
}

/// The process that owns the window the user is in, or `None` when no window has focus
/// (the desktop, or the moment focus passes between windows).
pub fn foreground_pid() -> Option<u32> {
    let hwnd = unsafe { GetForegroundWindow() };
    if hwnd.is_null() {
        return None;
    }
    let mut pid = 0u32;
    unsafe { GetWindowThreadProcessId(hwnd, &mut pid) };
    (pid != 0).then_some(pid)
}

unsafe extern "system" fn close_window(hwnd: HWND, lparam: LPARAM) -> BOOL {
    let (pid, asked) = &mut *(lparam as *mut (u32, usize));
    let mut owner = 0u32;
    GetWindowThreadProcessId(hwnd, &mut owner);
    if owner == *pid && IsWindowVisible(hwnd) != 0 && GetWindow(hwnd, GW_OWNER).is_null() && PostMessageW(hwnd, WM_CLOSE, 0, 0) != 0 {
        *asked += 1;
    }
    1
}

/// Asks a game to close the way its window's close button does: WM_CLOSE to each of its
/// visible top-level windows. Returns how many were asked; a game may still ask the player
/// to confirm, or not close at all.
pub fn request_close(pid: u32) -> Result<usize, Error> {
    let mut state = (pid, 0usize);
    if unsafe { EnumWindows(Some(close_window), &mut state as *mut _ as LPARAM) } == 0 {
        return Err(os_error("EnumWindows"));
    }
    Ok(state.1)
}

fn open_to_wait(pid: u32, rights: u32) -> Result<Option<Handle>, Error> {
    let h = unsafe { OpenProcess(rights, 0, pid) };
    if h.is_null() {
        if unsafe { GetLastError() } == ERROR_INVALID_PARAMETER {
            return Ok(None); // no such process: it has exited
        }
        return Err(os_error(format!("OpenProcess({pid})")));
    }
    Ok(Some(Handle(h)))
}

/// Waits up to `timeout` for the process to exit. `true` once it has.
pub fn wait_exit(pid: u32, timeout: std::time::Duration) -> Result<bool, Error> {
    let Some(h) = open_to_wait(pid, PROCESS_SYNCHRONIZE)? else { return Ok(true) };
    match unsafe { WaitForSingleObject(h.0, timeout.as_millis().min(u32::MAX as u128 - 1) as u32) } {
        WAIT_OBJECT_0 => Ok(true),
        WAIT_TIMEOUT => Ok(false),
        _ => Err(os_error(format!("waiting for process {pid} to exit"))),
    }
}

/// Ends the process at once, as Task Manager's End task does. Only on the player's word:
/// whatever the game had not saved is lost.
pub fn terminate(pid: u32) -> Result<(), Error> {
    let Some(h) = open_to_wait(pid, PROCESS_TERMINATE | PROCESS_SYNCHRONIZE)? else { return Ok(()) };
    if unsafe { TerminateProcess(h.0, 1) } == 0 {
        return Err(os_error(format!("TerminateProcess({pid})")));
    }
    Ok(())
}

/// A snapshot of every running process, and the first entry in it.
pub(crate) fn first_process() -> Result<(Handle, PROCESSENTRY32W), Error> {
    let snap = unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
    if snap == INVALID_HANDLE_VALUE {
        return Err(os_error("CreateToolhelp32Snapshot(processes)"));
    }
    let snap = Handle(snap);
    let mut entry: PROCESSENTRY32W = unsafe { std::mem::zeroed() };
    entry.dwSize = std::mem::size_of::<PROCESSENTRY32W>() as u32;
    if unsafe { Process32FirstW(snap.0, &mut entry) } == 0 {
        return Err(os_error("Process32FirstW"));
    }
    Ok((snap, entry))
}

/// Every running process, window or not: its id and executable file name (`Game.exe`), as
/// the system's process list gives it, with no process opened.
pub fn list_all() -> Result<Vec<(u32, String)>, Error> {
    let (snap, mut entry) = first_process()?;
    let mut out = Vec::new();
    loop {
        if entry.th32ProcessID != 0 {
            out.push((entry.th32ProcessID, from_wide(&entry.szExeFile)));
        }
        if unsafe { Process32NextW(snap.0, &mut entry) } == 0 {
            if unsafe { GetLastError() } != ERROR_NO_MORE_FILES {
                return Err(os_error("Process32NextW"));
            }
            break;
        }
    }
    Ok(out)
}

/// Every running process whose executable is inside `dir` (compared without case), with its
/// path. A process that does not let this one read its path (a protected or elevated one), one
/// with no executable, or one that exits while being looked at is not listed.
pub fn running_in(dir: &Path) -> Result<Vec<(u32, PathBuf)>, Error> {
    let (snap, mut entry) = first_process()?;
    let base = dir.to_string_lossy().replace('/', "\\").trim_end_matches('\\').to_lowercase() + "\\";
    let mut out = Vec::new();
    loop {
        let pid = entry.th32ProcessID;
        if pid != 0 && pid != std::process::id() {
            match exe_path(pid) {
                Ok(p) if p.to_string_lossy().to_lowercase().starts_with(&base) => out.push((pid, p)),
                Ok(_) => {}
                // System, Registry and Memory Compression have no executable. An elevated caller
                // can open them, and then the path query fails with ERROR_GEN_FAILURE.
                Err(Error::Os { source, .. })
                    if source.raw_os_error().is_some_and(|c| {
                        let c = c as u32;
                        c == ERROR_ACCESS_DENIED || c == ERROR_INVALID_PARAMETER || c == ERROR_GEN_FAILURE
                    }) => {}
                // A process exiting while it is read gives other errors; one that has exited is
                // not running from anywhere.
                Err(e) => {
                    if !wait_exit(pid, std::time::Duration::ZERO)? {
                        return Err(e);
                    }
                }
            }
        }
        if unsafe { Process32NextW(snap.0, &mut entry) } == 0 {
            if unsafe { GetLastError() } != ERROR_NO_MORE_FILES {
                return Err(os_error("Process32NextW"));
            }
            break;
        }
    }
    Ok(out)
}

/// A snapshot of a process's 64- and 32-bit modules. CreateToolhelp32Snapshot fails with
/// ERROR_BAD_LENGTH while the process is loading or unloading a module, and its documentation
/// says to call it again until it succeeds.
pub(crate) fn snapshot_modules(pid: u32) -> HANDLE {
    loop {
        let snap = unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid) };
        if snap != INVALID_HANDLE_VALUE || unsafe { GetLastError() } != ERROR_BAD_LENGTH {
            return snap;
        }
        std::thread::yield_now();
    }
}

/// Hands `each` every module loaded in a process, in the order the snapshot lists them, until
/// it answers `false`. A walk that stops before the snapshot's end is an error, so a list cut
/// short is never taken for the whole of it.
pub(crate) fn each_module(pid: u32, each: &mut dyn FnMut(&MODULEENTRY32W) -> bool) -> Result<(), Error> {
    let snap = snapshot_modules(pid);
    if snap == INVALID_HANDLE_VALUE {
        return Err(os_error(format!("CreateToolhelp32Snapshot({pid})")));
    }
    let snap = Handle(snap);
    let mut entry: MODULEENTRY32W = unsafe { std::mem::zeroed() };
    entry.dwSize = std::mem::size_of::<MODULEENTRY32W>() as u32;
    let mut ok = unsafe { Module32FirstW(snap.0, &mut entry) };
    let mut step = "Module32FirstW";
    while ok != 0 {
        if !each(&entry) {
            return Ok(());
        }
        ok = unsafe { Module32NextW(snap.0, &mut entry) };
        step = "Module32NextW";
    }
    if unsafe { GetLastError() } != ERROR_NO_MORE_FILES {
        return Err(os_error(format!("{step}({pid})")));
    }
    Ok(())
}

/// The file names of the modules loaded in a process.
pub fn module_names(pid: u32) -> Result<Vec<String>, Error> {
    let mut names = Vec::new();
    each_module(pid, &mut |module| {
        names.push(from_wide(&module.szModule));
        true
    })?;
    Ok(names)
}

/// The full path of a module loaded in a process, by its file name.
pub fn module_path(pid: u32, name: &str) -> Result<Option<PathBuf>, Error> {
    let Some(module) = module_named(pid, name)? else { return Ok(None) };
    match path_of_module(pid, module) {
        // The game may have unloaded it since the snapshot.
        Err(_) if module_named(pid, name)?.is_none() => Ok(None),
        path => path.map(Some),
    }
}

fn module_named(pid: u32, name: &str) -> Result<Option<HMODULE>, Error> {
    let mut found = None;
    each_module(pid, &mut |module| {
        if from_wide(&module.szModule).eq_ignore_ascii_case(name) {
            found = Some(module.hModule);
        }
        found.is_none()
    })?;
    Ok(found)
}

/// The snapshot's own szExePath has been through the ANSI code page, so a folder that code page
/// cannot spell reads there as question marks; this is the path as the process has it.
fn path_of_module(pid: u32, module: HMODULE) -> Result<PathBuf, Error> {
    let process = unsafe { OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, 0, pid) };
    if process.is_null() {
        return Err(os_error(format!("OpenProcess({pid})")));
    }
    let process = Handle(process);
    // The longest path Windows has.
    let mut path = vec![0u16; 32768];
    let n = unsafe { K32GetModuleFileNameExW(process.0, module, path.as_mut_ptr(), path.len() as u32) };
    if n == 0 {
        return Err(os_error(format!("GetModuleFileNameExW({pid})")));
    }
    Ok(PathBuf::from(OsString::from_wide(&path[..n as usize])))
}

/// The file name of the Headstart backend loaded in a process, if one is.
pub fn backend_module(pid: u32) -> Result<Option<String>, Error> {
    let mut found = None;
    each_module(pid, &mut |module| {
        let name = from_wide(&module.szModule);
        if super::is_backend(&name) {
            found = Some(name);
        }
        found.is_none()
    })?;
    Ok(found)
}


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lists_this_test_process_by_its_file_name() {
        let own = std::env::current_exe().unwrap();
        let name = own.file_name().unwrap().to_string_lossy();
        assert!(list_all().unwrap().iter().any(|(pid, n)| *pid == std::process::id() && n.eq_ignore_ascii_case(&name)));
    }

    #[test]
    fn finds_the_path_of_a_loaded_module() {
        let k = module_path(std::process::id(), "KERNEL32.DLL").unwrap().unwrap();
        assert!(k.is_absolute() && k.file_name().unwrap().eq_ignore_ascii_case("kernel32.dll"), "{}", k.display());
        assert_eq!(module_path(std::process::id(), "no-such-module.dll").unwrap(), None);
    }
}
