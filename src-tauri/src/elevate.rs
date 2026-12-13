// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Running headstart-cli as administrator, for the few things Headstart does outside its own folders.

use std::io;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;

use windows_sys::Win32::Foundation::{CloseHandle, WAIT_OBJECT_0};
use windows_sys::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED, COINIT_DISABLE_OLE1DDE};
use windows_sys::Win32::System::Threading::{GetExitCodeProcess, WaitForSingleObject, INFINITE};
use windows_sys::Win32::UI::Shell::{ShellExecuteExW, SEE_MASK_FLAG_NO_UI, SEE_MASK_NOASYNC, SEE_MASK_NOCLOSEPROCESS, SHELLEXECUTEINFOW};
use windows_sys::Win32::UI::WindowsAndMessaging::SW_HIDE;

/// Runs `cli command` as administrator, once Windows has asked, and gives its exit code when it
/// ends. ERROR_CANCELLED is the prompt answered with a no.
pub fn run(cli: &Path, command: &str) -> io::Result<u32> {
    // ShellExecuteEx may load COM objects, which want an apartment of their own.
    std::thread::scope(|s| s.spawn(|| run_here(cli, command)).join().expect("the elevating thread does not panic"))
}

fn run_here(cli: &Path, command: &str) -> io::Result<u32> {
    let file: Vec<u16> = cli.as_os_str().encode_wide().chain([0]).collect();
    let wide = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<u16>>();
    let (verb, args) = (wide("runas"), wide(command));
    // SAFETY: the strings live through the call, the process handle is this thread's to close, and
    // COM is let go on the thread that took it.
    unsafe {
        let com = CoInitializeEx(std::ptr::null(), (COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE) as u32);
        let mut info: SHELLEXECUTEINFOW = std::mem::zeroed();
        info.cbSize = size_of::<SHELLEXECUTEINFOW>() as u32;
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = verb.as_ptr();
        info.lpFile = file.as_ptr();
        info.lpParameters = args.as_ptr();
        info.nShow = SW_HIDE;
        let ran = ShellExecuteExW(&mut info) != 0;
        let error = io::Error::last_os_error();
        let mut code = 1;
        let ended = ran && WaitForSingleObject(info.hProcess, INFINITE) == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &mut code) != 0;
        let wait_error = io::Error::last_os_error();
        if ran {
            CloseHandle(info.hProcess);
        }
        if com >= 0 {
            CoUninitialize();
        }
        match (ran, ended) {
            (true, true) => Ok(code),
            (true, false) => Err(wait_error),
            (false, _) => Err(error),
        }
    }
}
