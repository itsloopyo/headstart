// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the guard reads from Windows: the game's modules and parent, and the processes,
//! drivers and services running around it.

use windows_sys::Win32::Foundation::{
    GetLastError, ERROR_INVALID_PARAMETER, ERROR_NO_MORE_FILES, ERROR_SERVICE_DOES_NOT_EXIST,
};
use windows_sys::Win32::System::Diagnostics::ToolHelp::Process32NextW;
use windows_sys::Win32::System::Services::{
    CloseServiceHandle, OpenSCManagerW, OpenServiceW, QueryServiceStatus, SC_HANDLE, SC_MANAGER_CONNECT, SERVICE_QUERY_STATUS,
    SERVICE_STATUS, SERVICE_STOPPED,
};
use windows_sys::Win32::System::Threading::{OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION};

use super::{Around, Facts, Parent, ServiceState, SERVICES};
use crate::process::{image_of, started_of};
use crate::win::{from_wide, os_error, wide, Handle};
use crate::Error;

struct Service(SC_HANDLE);
impl Drop for Service {
    fn drop(&mut self) {
        unsafe { CloseServiceHandle(self.0) };
    }
}

fn open(pid: u32) -> Result<Option<Handle>, Error> {
    let h = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
    if h.is_null() {
        // The process id names no process: it has exited.
        if unsafe { GetLastError() } == ERROR_INVALID_PARAMETER {
            return Ok(None);
        }
        return Err(os_error(format!("OpenProcess({pid})")));
    }
    Ok(Some(Handle(h)))
}

/// Every running process: its id, its parent's id and its file name.
fn processes() -> Result<Vec<(u32, u32, String)>, Error> {
    let (snap, mut entry) = crate::process::first_process()?;
    let mut out = Vec::new();
    loop {
        out.push((entry.th32ProcessID, entry.th32ParentProcessID, from_wide(&entry.szExeFile)));
        if unsafe { Process32NextW(snap.0, &mut entry) } == 0 {
            if unsafe { GetLastError() } != ERROR_NO_MORE_FILES {
                return Err(os_error("Process32NextW"));
            }
            break;
        }
    }
    Ok(out)
}

/// The process that started `pid`. Windows keeps only the parent's id, which a later
/// process can be given once the parent exits, so a "parent" started after the game
/// is no parent: `Parent::Gone`.
fn parent(pid: u32, all: &[(u32, u32, String)]) -> Result<Parent, Error> {
    let child = open(pid)?.ok_or_else(|| Error::Invalid(format!("process {pid} is not running")))?;
    let child_created = started_of(&child, pid)?;
    let ppid = all.iter().find(|p| p.0 == pid).map(|p| p.1).ok_or_else(|| Error::Invalid(format!("process {pid} is not running")))?;
    let Some(parent) = open(ppid)? else { return Ok(Parent::Gone) };
    if started_of(&parent, ppid)? > child_created {
        return Ok(Parent::Gone);
    }
    Ok(Parent::Running { pid: ppid, exe: image_of(&parent, ppid)? })
}

#[link(name = "ntdll")]
extern "system" {
    fn NtQuerySystemInformation(class: u32, information: *mut core::ffi::c_void, length: u32, returned: *mut u32) -> i32;
}

/// The file names of the loaded kernel drivers. Not through EnumDeviceDrivers: since Windows
/// 11 24H2 it hands a process without the debug privilege a zero for every driver's address,
/// and GetDeviceDriverBaseName names ntoskrnl.exe for a zero, so that list names no driver.
/// The system's module list still carries every name.
fn drivers() -> Result<Vec<String>, Error> {
    const SYSTEM_MODULE_INFORMATION: u32 = 11;
    const STATUS_INFO_LENGTH_MISMATCH: i32 = 0xC000_0004_u32 as i32;
    // u64s, so the list is aligned for the pointers it holds.
    let mut list: Vec<u64> = Vec::new();
    loop {
        let mut bytes = 0u32;
        // SAFETY: the buffer is `list.len() * 8` bytes long, and `bytes` outlives the call.
        let status = unsafe { NtQuerySystemInformation(SYSTEM_MODULE_INFORMATION, list.as_mut_ptr().cast(), (list.len() * 8) as u32, &mut bytes) };
        if status == STATUS_INFO_LENGTH_MISMATCH {
            // Room for the drivers loaded between this call and the next, and always more
            // than before, so a size that comes back no larger cannot spin this.
            list.resize((bytes as usize / 8).max(list.len() * 2) + 1024, 0);
            continue;
        }
        if status < 0 {
            return Err(Error::Invalid(format!("NtQuerySystemInformation(modules) failed with status {status:#010x}")));
        }
        // SAFETY: the call wrote `bytes` bytes, no more than the buffer holds.
        let read = unsafe { std::slice::from_raw_parts(list.as_ptr().cast::<u8>(), (bytes as usize).min(list.len() * 8)) };
        return driver_names(read);
    }
}

/// The file names in a system module list (RTL_PROCESS_MODULES): a count, then one entry
/// for each module with its path and where the file name starts in it.
fn driver_names(list: &[u8]) -> Result<Vec<String>, Error> {
    const POINTER: usize = std::mem::size_of::<usize>();
    const PATH: usize = 256;
    // Section, MappedBase, ImageBase; ImageSize, Flags; four u16s, the last the name's offset.
    const NAME_OFFSET_AT: usize = 3 * POINTER + 8 + 6;
    const PATH_AT: usize = NAME_OFFSET_AT + 2;
    const ENTRY: usize = PATH_AT + PATH;
    let unread = |why: &str| Error::Invalid(format!("the driver list did not read: {why}"));
    let count = list.get(..4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize).ok_or_else(|| unread("it is cut short"))?;
    // Windows always has drivers loaded.
    if count == 0 {
        return Err(unread("it names no driver"));
    }
    let mut out = Vec::new();
    for n in 0..count {
        let entry = list.get(POINTER + n * ENTRY..POINTER + (n + 1) * ENTRY).ok_or_else(|| unread("it is cut short"))?;
        let path = &entry[PATH_AT..];
        let path = &path[..path.iter().position(|&b| b == 0).unwrap_or(PATH)];
        let at = u16::from_le_bytes([entry[NAME_OFFSET_AT], entry[NAME_OFFSET_AT + 1]]) as usize;
        let name = path.get(at..).filter(|name| !name.is_empty()).ok_or_else(|| unread("a driver in it has no name"))?;
        out.push(String::from_utf8_lossy(name).into_owned());
    }
    Ok(out)
}

/// Each of `SERVICES` as the service manager has it.
fn services() -> Result<Vec<(&'static str, ServiceState)>, Error> {
    let scm = unsafe { OpenSCManagerW(std::ptr::null(), std::ptr::null(), SC_MANAGER_CONNECT) };
    if scm.is_null() {
        return Err(os_error("OpenSCManagerW"));
    }
    let scm = Service(scm);
    let mut out = Vec::new();
    for (name, _) in SERVICES {
        let s = unsafe { OpenServiceW(scm.0, wide(name).as_ptr(), SERVICE_QUERY_STATUS) };
        if s.is_null() {
            if unsafe { GetLastError() } == ERROR_SERVICE_DOES_NOT_EXIST {
                out.push((*name, ServiceState::NotInstalled));
                continue;
            }
            return Err(os_error(format!("OpenServiceW({name})")));
        }
        let s = Service(s);
        let mut status: SERVICE_STATUS = unsafe { std::mem::zeroed() };
        if unsafe { QueryServiceStatus(s.0, &mut status) } == 0 {
            return Err(os_error(format!("QueryServiceStatus({name})")));
        }
        out.push((*name, if status.dwCurrentState == SERVICE_STOPPED { ServiceState::Stopped } else { ServiceState::NotStopped }));
    }
    Ok(out)
}

/// What runs on the machine, read now.
pub fn around() -> Result<Around, Error> {
    Ok(Around { processes: processes()?.into_iter().map(|p| p.2).collect(), drivers: drivers()?, services: services()? })
}

/// The game's modules. A list that does not hold the game's own executable was not read.
fn modules(pid: u32) -> Result<Vec<String>, Error> {
    let exe = crate::process::exe_path(pid)?;
    let name = exe.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let modules = crate::process::module_names(pid)?;
    if !modules.iter().any(|m| m.eq_ignore_ascii_case(&name)) {
        return Err(Error::Invalid(format!("the module list of process {pid} came back without {name}, so it was not read whole")));
    }
    Ok(modules)
}

/// Everything `problem` reads about the game in `pid`.
pub fn facts(pid: u32) -> Result<Facts, Error> {
    let all = processes()?;
    let parent = parent(pid, &all)?;
    Ok(Facts {
        modules: modules(pid)?,
        parent,
        around: Around { processes: all.into_iter().map(|p| p.2).collect(), drivers: drivers()?, services: services()? },
    })
}

/// The game's modules and what runs around it, for a game already loaded into.
pub fn loaded(pid: u32) -> Result<(Vec<String>, Around), Error> {
    Ok((modules(pid)?, around()?))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn module_list(paths: &[(&str, u16)]) -> Vec<u8> {
        let pointer = std::mem::size_of::<usize>();
        let mut list = vec![0u8; pointer];
        list[..4].copy_from_slice(&(paths.len() as u32).to_le_bytes());
        for (path, name_at) in paths {
            let mut entry = vec![0u8; 3 * pointer + 16 + 256];
            entry[3 * pointer + 14..3 * pointer + 16].copy_from_slice(&name_at.to_le_bytes());
            entry[3 * pointer + 16..3 * pointer + 16 + path.len()].copy_from_slice(path.as_bytes());
            list.extend(entry);
        }
        list
    }

    #[test]
    fn the_driver_list_names_each_driver_by_its_file() {
        let list = module_list(&[(r"\SystemRoot\system32\ntoskrnl.exe", 21), (r"\SystemRoot\System32\drivers\EasyAntiCheat.sys", 29)]);
        assert_eq!(driver_names(&list).unwrap(), ["ntoskrnl.exe", "EasyAntiCheat.sys"]);
    }

    #[test]
    fn a_driver_list_that_is_empty_cut_short_or_holds_a_nameless_driver_was_not_read() {
        let whole = module_list(&[(r"\SystemRoot\system32\ntoskrnl.exe", 21), (r"\x\BEDaisy.sys", 3)]);
        for (list, why) in [
            (module_list(&[]), "it names no driver"),
            (whole[..whole.len() - 1].to_vec(), "it is cut short"),
            (whole[..2].to_vec(), "it is cut short"),
            (module_list(&[("", 0)]), "a driver in it has no name"),
            (module_list(&[(r"\x\a.sys", 40)]), "a driver in it has no name"),
        ] {
            assert_eq!(driver_names(&list).unwrap_err().to_string(), format!("the driver list did not read: {why}"));
        }
    }

    #[test]
    fn the_live_driver_list_names_more_than_the_kernel() {
        let drivers = drivers().unwrap();
        assert!(drivers.iter().any(|d| d.eq_ignore_ascii_case("ntoskrnl.exe")), "{drivers:?}");
        let mut distinct = drivers.clone();
        distinct.sort();
        distinct.dedup();
        assert!(distinct.len() > 10, "a list that repeats one name was read from zeroed addresses: {drivers:?}");
    }
}
