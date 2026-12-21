// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Loads a backend DLL into a running game with LoadLibraryW on a remote thread. The
//! backend does its work on a thread it starts from DllMain, so the remote LoadLibraryW
//! returns as soon as the DLL is mapped. A 32-bit game under WOW64 gets the address of
//! its own 32-bit LoadLibraryW, read from the export table of the kernel32 it has loaded.

use std::ffi::c_void;
use std::path::Path;

use windows_sys::Win32::Foundation::{HANDLE, INVALID_HANDLE_VALUE, WAIT_OBJECT_0};
use windows_sys::Win32::System::Diagnostics::Debug::{ReadProcessMemory, WriteProcessMemory};
use windows_sys::Win32::System::Diagnostics::ToolHelp::{Module32FirstW, Module32NextW, MODULEENTRY32W};
use windows_sys::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows_sys::Win32::System::Memory::{VirtualAllocEx, VirtualFreeEx, MEM_COMMIT, MEM_RELEASE, MEM_RESERVE, PAGE_READWRITE};
use windows_sys::Win32::System::Threading::{
    CreateRemoteThread, GetExitCodeThread, OpenProcess, WaitForSingleObject, PROCESS_CREATE_THREAD,
    PROCESS_QUERY_INFORMATION, PROCESS_SYNCHRONIZE, PROCESS_VM_OPERATION, PROCESS_VM_READ, PROCESS_VM_WRITE,
};

use crate::process::{is_x86, module_names};
use crate::win::{from_wide, os_error, wide, Handle};
use crate::Error;

const LOAD_TIMEOUT_MS: u32 = 30_000;

/// Whether a module with this DLL's file name is loaded in the process.
pub fn is_loaded(pid: u32, dll: &Path) -> Result<bool, Error> {
    let name = dll.file_name().ok_or_else(|| Error::Invalid(format!("{} names no file", dll.display())))?;
    let name = name.to_string_lossy();
    Ok(module_names(pid)?.iter().any(|m| m.eq_ignore_ascii_case(&name)))
}

/// The backend DLL the game in `pid` loaded: a copy of `bundled` by its file name, wherever
/// it was loaded from (a rig loads one from its own folder), or `bundled` while none is.
pub fn loaded_dll(pid: u32, bundled: &Path) -> Result<std::path::PathBuf, Error> {
    let name = bundled.file_name().ok_or_else(|| Error::Invalid(format!("{} names no file", bundled.display())))?;
    Ok(crate::process::module_path(pid, &name.to_string_lossy())?.unwrap_or_else(|| bundled.to_path_buf()))
}

/// Refuses what `inject` would refuse before it touches the process: a DLL that is not
/// there, one already loaded, or one whose bitness is not the process's. A caller that writes
/// files for the game runs this first, so a refused load leaves nothing behind.
pub fn check(pid: u32, dll: &Path) -> Result<(), Error> {
    resolve(pid, dll).map(|_| ())
}

/// The DLL's absolute path and whether the process is 32-bit, once `check` passes.
fn resolve(pid: u32, dll: &Path) -> Result<(std::path::PathBuf, bool), Error> {
    crate::scs::check_not_plugin(dll)?;
    let full = std::path::absolute(dll).map_err(|e| Error::Io { what: format!("resolving {}", dll.display()), source: e })?;
    if !full.is_file() {
        return Err(Error::Invalid(format!("backend DLL not found: {}", full.display())));
    }
    if is_loaded(pid, &full)? {
        return Err(Error::AlreadyLoaded { pid, dll: full.display().to_string() });
    }
    let x86 = is_x86(pid)?;
    let dll_x86 = dll_is_x86(&full)?;
    if dll_x86 != x86 {
        return Err(Error::Invalid(format!(
            "{} is a {} DLL and process {pid} is {}",
            full.display(),
            bits(dll_x86),
            bits(x86)
        )));
    }
    Ok((full, x86))
}

pub fn inject(pid: u32, dll: &Path) -> Result<(), Error> {
    inject_within(pid, dll, None, LOAD_TIMEOUT_MS)
}

/// `inject`, with the game told to load `load_as`: the path the game sees `dll` by, for
/// Headstart on Linux, whose game may run in a container that shows the file elsewhere
/// (wine_load.rs). The checks read `dll`.
pub fn inject_as(pid: u32, dll: &Path, load_as: &str) -> Result<(), Error> {
    inject_within(pid, dll, Some(load_as), LOAD_TIMEOUT_MS)
}

fn inject_within(pid: u32, dll: &Path, load_as: Option<&str>, wait_ms: u32) -> Result<(), Error> {
    let (full, x86) = resolve(pid, dll)?;

    let process = unsafe {
        OpenProcess(
            PROCESS_CREATE_THREAD
                | PROCESS_QUERY_INFORMATION
                | PROCESS_VM_OPERATION
                | PROCESS_VM_WRITE
                | PROCESS_VM_READ
                | PROCESS_SYNCHRONIZE,
            0,
            pid,
        )
    };
    if process.is_null() {
        return Err(os_error(format!("OpenProcess({pid})")));
    }
    let process = Handle(process);

    let path = wide(&load_as.map_or_else(|| full.as_os_str().to_string_lossy().into_owned(), str::to_string));
    let bytes = path.len() * 2;
    let remote = unsafe { VirtualAllocEx(process.0, std::ptr::null(), bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) };
    if remote.is_null() {
        return Err(os_error("VirtualAllocEx"));
    }
    struct Remote(HANDLE, *mut c_void);
    impl Drop for Remote {
        fn drop(&mut self) {
            unsafe { VirtualFreeEx(self.0, self.1, 0, MEM_RELEASE) };
        }
    }
    let remote = Remote(process.0, remote);

    let mut written = 0usize;
    if unsafe { WriteProcessMemory(process.0, remote.1, path.as_ptr() as *const c_void, bytes, &mut written) } == 0
        || written != bytes
    {
        return Err(os_error("WriteProcessMemory"));
    }

    let load_library: usize = if x86 {
        load_library_w_x86(process.0, pid)?
    } else {
        // kernel32 is mapped at the same address in every 64-bit process of a boot session.
        let kernel32 = wide("kernel32.dll");
        let f = unsafe { GetProcAddress(GetModuleHandleW(kernel32.as_ptr()), c"LoadLibraryW".as_ptr() as *const u8) };
        let Some(f) = f else { return Err(os_error("GetProcAddress(LoadLibraryW)")) };
        f as usize
    };

    let thread = unsafe {
        CreateRemoteThread(
            process.0,
            std::ptr::null(),
            0,
            Some(std::mem::transmute::<usize, unsafe extern "system" fn(*mut c_void) -> u32>(load_library)),
            remote.1,
            0,
            std::ptr::null_mut(),
        )
    };
    if thread.is_null() {
        return Err(os_error("CreateRemoteThread"));
    }
    let thread = Handle(thread);

    if unsafe { WaitForSingleObject(thread.0, wait_ms) } != WAIT_OBJECT_0 {
        // The thread is still in the game and may not have read the path yet: freeing it
        // would crash the game when the thread runs, so the path stays there.
        std::mem::forget(remote);
        return Err(Error::LoadTimedOut { pid, secs: wait_ms / 1000 });
    }
    let mut module = 0u32;
    if unsafe { GetExitCodeThread(thread.0, &mut module) } == 0 {
        return Err(os_error("GetExitCodeThread"));
    }
    if load_failed(module, x86, || is_loaded(pid, &full))? {
        return Err(Error::Invalid(format!(
            "LoadLibraryW failed in process {pid} for {}: the DLL or one of its imports could not be loaded there",
            full.display()
        )));
    }
    Ok(())
}

/// Whether a LoadLibraryW thread's exit code says the load failed. The exit code is the low
/// half of the HMODULE, so in a 64-bit process an image based on a multiple of 4 GiB gives
/// zero as a failed load does, and only the process's module list tells the two apart.
fn load_failed(exit_code: u32, x86: bool, loaded: impl FnOnce() -> Result<bool, Error>) -> Result<bool, Error> {
    if exit_code != 0 {
        return Ok(false);
    }
    if x86 {
        return Ok(true);
    }
    Ok(!loaded()?)
}

fn bits(x86: bool) -> &'static str {
    if x86 {
        "32-bit"
    } else {
        "64-bit"
    }
}

/// Whether a DLL on disk is built for x86, from its PE header. Any machine but x86 and
/// x64 is refused.
fn dll_is_x86(dll: &Path) -> Result<bool, Error> {
    let bytes = std::fs::read(dll).map_err(|e| Error::Io { what: format!("reading {}", dll.display()), source: e })?;
    let bad = || Error::Invalid(format!("{} is not a PE image", dll.display()));
    let at = |o: usize, n: usize| bytes.get(o..o + n).ok_or_else(bad);
    if at(0, 2)? != b"MZ" {
        return Err(bad());
    }
    let pe = u32::from_le_bytes(at(0x3C, 4)?.try_into().unwrap()) as usize;
    if at(pe, 4)? != b"PE\0\0" {
        return Err(bad());
    }
    match u16::from_le_bytes(at(pe + 4, 2)?.try_into().unwrap()) {
        0x014C => Ok(true),
        0x8664 => Ok(false),
        m => Err(Error::Invalid(format!("{} is built for machine {m:#06x}, neither x86 nor x64", dll.display()))),
    }
}

fn read_remote(process: HANDLE, addr: usize, out: &mut [u8]) -> Result<(), Error> {
    let mut got = 0usize;
    if unsafe { ReadProcessMemory(process, addr as *const c_void, out.as_mut_ptr() as *mut c_void, out.len(), &mut got) } == 0
        || got != out.len()
    {
        return Err(os_error(format!("ReadProcessMemory({addr:#x}, {})", out.len())));
    }
    Ok(())
}

fn remote_u32(process: HANDLE, addr: usize) -> Result<u32, Error> {
    let mut b = [0u8; 4];
    read_remote(process, addr, &mut b)?;
    Ok(u32::from_le_bytes(b))
}

/// The base of the 32-bit kernel32 a WOW64 process has loaded.
fn kernel32_x86_base(pid: u32) -> Result<usize, Error> {
    // TH32CS_SNAPMODULE32 only adds the 32-bit modules to a TH32CS_SNAPMODULE snapshot;
    // alone it lists nothing.
    let snap = crate::process::snapshot_modules(pid);
    if snap == INVALID_HANDLE_VALUE {
        return Err(os_error(format!("CreateToolhelp32Snapshot(32-bit modules of {pid})")));
    }
    let snap = Handle(snap);
    let mut entry: MODULEENTRY32W = unsafe { std::mem::zeroed() };
    entry.dwSize = std::mem::size_of::<MODULEENTRY32W>() as u32;
    let mut ok = unsafe { Module32FirstW(snap.0, &mut entry) };
    while ok != 0 {
        // The 64-bit modules of a WOW64 process all sit above 4 GB, out of a 32-bit thread's reach.
        if from_wide(&entry.szModule).eq_ignore_ascii_case("kernel32.dll")
            && (entry.modBaseAddr as u64) < 1 << 32
        {
            return Ok(entry.modBaseAddr as usize);
        }
        ok = unsafe { Module32NextW(snap.0, &mut entry) };
    }
    Err(Error::Invalid(format!("process {pid} has no 32-bit kernel32.dll loaded yet")))
}

/// LoadLibraryW in a WOW64 process, from the export table of its own kernel32.
fn load_library_w_x86(process: HANDLE, pid: u32) -> Result<usize, Error> {
    let base = kernel32_x86_base(pid)?;
    let nt = base + remote_u32(process, base + 0x3C)? as usize;
    // IMAGE_NT_HEADERS32: the export directory is the first data directory, at 0x78.
    let export_rva = remote_u32(process, nt + 0x78)? as usize;
    let export_size = remote_u32(process, nt + 0x7C)? as usize;
    let mut dir = [0u8; 40];
    read_remote(process, base + export_rva, &mut dir)?;
    let field = |o: usize| u32::from_le_bytes(dir[o..o + 4].try_into().unwrap()) as usize;
    let (count, functions, names, ordinals) = (field(24), field(28), field(32), field(36));
    let mut name = [0u8; 13];
    for i in 0..count {
        let name_rva = remote_u32(process, base + names + i * 4)? as usize;
        read_remote(process, base + name_rva, &mut name)?;
        if &name != b"LoadLibraryW\0" {
            continue;
        }
        let mut ordinal = [0u8; 2];
        read_remote(process, base + ordinals + i * 2, &mut ordinal)?;
        let rva = remote_u32(process, base + functions + u16::from_le_bytes(ordinal) as usize * 4)? as usize;
        if rva >= export_rva && rva < export_rva + export_size {
            return Err(Error::Invalid(format!(
                "process {pid}'s kernel32 forwards LoadLibraryW elsewhere, which this injector does not follow"
            )));
        }
        return Ok(base + rva);
    }
    Err(Error::Invalid(format!("process {pid}'s 32-bit kernel32 exports no LoadLibraryW")))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::{Child, Command, Stdio};
    use std::time::{Duration, Instant};

    struct Kill(Child);
    impl Drop for Kill {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    fn windows(rel: &str) -> std::path::PathBuf {
        Path::new(&std::env::var("SystemRoot").unwrap()).join(rel)
    }

    fn ping(dir: &str) -> Kill {
        Kill(
            Command::new(windows(dir).join("PING.EXE"))
                .args(["-n", "60", "127.0.0.1"])
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .spawn()
                .unwrap(),
        )
    }

    /// A 32-bit ping that idles for a minute, once its kernel32 is loaded.
    fn x86_child() -> Kill {
        let child = ping("SysWOW64");
        let pid = child.0.id();
        let start = Instant::now();
        while kernel32_x86_base(pid).is_err() {
            assert!(start.elapsed() < Duration::from_secs(10), "the 32-bit ping never loaded kernel32");
            std::thread::sleep(Duration::from_millis(50));
        }
        child
    }

    #[test]
    fn loads_a_64_bit_dll_into_a_64_bit_process() {
        let child = ping("System32");
        let pid = child.0.id();
        let dll = windows(r"System32\msimg32.dll");
        let start = Instant::now();
        while module_names(pid).map_or(true, |m| !m.iter().any(|n| n.eq_ignore_ascii_case("kernel32.dll"))) {
            assert!(start.elapsed() < Duration::from_secs(10), "the 64-bit ping never loaded kernel32");
            std::thread::sleep(Duration::from_millis(50));
        }
        assert!(!is_x86(pid).unwrap());
        assert!(!is_loaded(pid, &dll).unwrap());
        inject(pid, &dll).unwrap();
        assert!(is_loaded(pid, &dll).unwrap());
    }

    #[test]
    fn a_load_that_outlasts_the_wait_still_finishes_in_the_game() {
        let child = ping("System32");
        let pid = child.0.id();
        let dll = windows(r"System32\msimg32.dll");
        let start = Instant::now();
        while module_names(pid).map_or(true, |m| !m.iter().any(|n| n.eq_ignore_ascii_case("kernel32.dll"))) {
            assert!(start.elapsed() < Duration::from_secs(10), "the 64-bit ping never loaded kernel32");
            std::thread::sleep(Duration::from_millis(50));
        }
        let gave_up = inject_within(pid, &dll, None, 0).unwrap_err().to_string();
        assert!(gave_up.contains("did not return within"), "{gave_up}");
        let start = Instant::now();
        while !is_loaded(pid, &dll).unwrap() {
            assert!(start.elapsed() < Duration::from_secs(10), "the load never finished: its path was freed under it");
            std::thread::sleep(Duration::from_millis(50));
        }
    }

    #[test]
    fn a_64_bit_dll_based_on_a_multiple_of_4_gib_is_not_a_failed_load() {
        assert!(!load_failed(0, false, || Ok(true)).unwrap());
        assert!(load_failed(0, false, || Ok(false)).unwrap());
        assert!(load_failed(0, true, || panic!("a 32-bit HMODULE fits the exit code")).unwrap());
        assert!(!load_failed(0x1000_0000, false, || panic!("a nonzero exit code is a loaded DLL")).unwrap());
    }

    #[test]
    fn loads_a_32_bit_dll_into_a_32_bit_process() {
        let child = x86_child();
        let pid = child.0.id();
        assert!(is_x86(pid).unwrap());
        let dll = windows(r"SysWOW64\msimg32.dll");
        assert!(!is_loaded(pid, &dll).unwrap());
        inject(pid, &dll).unwrap();
        assert!(is_loaded(pid, &dll).unwrap());
    }

    /// Runs a copy of ping and loads a copy of msimg32, both from `system` (a folder of Windows'),
    /// in a folder no one ANSI code page but UTF-8 spells.
    fn loads_in_a_mixed_script_folder(system: &str, x86: bool) {
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path().join("游戏 игра ゲーム 게임 เกม ığİ 𠮷");
        std::fs::create_dir(&dir).unwrap();
        let (exe, dll) = (dir.join("игра 游戏.exe"), dir.join("UniversalHeadTracking.Test.dll"));
        std::fs::copy(windows(system).join("PING.EXE"), &exe).unwrap();
        std::fs::copy(windows(system).join("msimg32.dll"), &dll).unwrap();
        let child = Kill(Command::new(&exe).args(["-n", "60", "127.0.0.1"]).stdout(Stdio::null()).stderr(Stdio::null()).spawn().unwrap());
        let pid = child.0.id();
        let start = Instant::now();
        let kernel32 = || module_names(pid).is_ok_and(|m| m.iter().any(|n| n.eq_ignore_ascii_case("kernel32.dll")));
        while if x86 { kernel32_x86_base(pid).is_err() } else { !kernel32() } {
            assert!(start.elapsed() < Duration::from_secs(10), "the copied ping never loaded kernel32");
            std::thread::sleep(Duration::from_millis(50));
        }
        assert_eq!(is_x86(pid).unwrap(), x86);
        assert_eq!(std::fs::canonicalize(crate::process::exe_path(pid).unwrap()).unwrap(), std::fs::canonicalize(&exe).unwrap());
        assert!(!is_loaded(pid, &dll).unwrap());
        inject(pid, &dll).unwrap();
        assert!(is_loaded(pid, &dll).unwrap());
        let loaded = loaded_dll(pid, Path::new("UniversalHeadTracking.Test.dll")).unwrap();
        assert_eq!(std::fs::canonicalize(loaded).unwrap(), std::fs::canonicalize(&dll).unwrap());
    }

    #[test]
    fn loads_a_64_bit_dll_from_and_into_a_mixed_script_folder() {
        loads_in_a_mixed_script_folder("System32", false);
    }

    #[test]
    fn loads_a_32_bit_dll_from_and_into_a_mixed_script_folder() {
        loads_in_a_mixed_script_folder("SysWOW64", true);
    }

    #[test]
    fn refuses_a_64_bit_dll_for_a_32_bit_process() {
        let child = x86_child();
        let dll = windows(r"System32\msimg32.dll");
        let err = check(child.0.id(), &dll).unwrap_err().to_string();
        assert!(err.contains("is a 64-bit DLL and process") && err.ends_with("is 32-bit"), "{err}");
        assert_eq!(inject(child.0.id(), &dll).unwrap_err().to_string(), err);
    }

    #[test]
    fn reads_the_machine_of_a_dll() {
        assert!(dll_is_x86(&windows(r"SysWOW64\kernel32.dll")).unwrap());
        assert!(!dll_is_x86(&windows(r"System32\kernel32.dll")).unwrap());
    }
}
