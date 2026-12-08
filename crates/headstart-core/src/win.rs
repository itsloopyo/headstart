// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the modules that call Windows share: its UTF-16 strings, a handle that closes
//! itself, and the error a failed call leaves.

use windows_sys::Win32::Foundation::{CloseHandle, HANDLE};

use crate::Error;

/// The error the Windows call named by `what` just left, from the thread's last error.
pub(crate) fn os_error(what: impl Into<String>) -> Error {
    Error::Os { what: what.into(), source: std::io::Error::last_os_error() }
}

pub(crate) fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

pub(crate) fn from_wide(buf: &[u16]) -> String {
    let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    String::from_utf16_lossy(&buf[..end])
}

pub(crate) struct Handle(pub(crate) HANDLE);

impl Drop for Handle {
    fn drop(&mut self) {
        unsafe { CloseHandle(self.0) };
    }
}
