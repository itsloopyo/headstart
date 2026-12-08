// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! This PC's local date and time, for log stamps and file names.

/// A moment in local time.
#[derive(Debug, Clone, Copy)]
pub struct Local {
    pub year: u16,
    pub month: u16,
    pub day: u16,
    pub hour: u16,
    pub minute: u16,
    pub second: u16,
    pub millis: u16,
}

/// Now, in this PC's time zone.
#[cfg(windows)]
pub fn now() -> Local {
    // SAFETY: GetLocalTime fills the struct it is given and cannot fail.
    let t = unsafe {
        let mut t = std::mem::zeroed();
        windows_sys::Win32::System::SystemInformation::GetLocalTime(&mut t);
        t
    };
    Local { year: t.wYear, month: t.wMonth, day: t.wDay, hour: t.wHour, minute: t.wMinute, second: t.wSecond, millis: t.wMilliseconds }
}

/// Now, in this PC's time zone (the TZ variable, else /etc/localtime).
#[cfg(not(windows))]
pub fn now() -> Local {
    let since = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    let secs = since.as_secs() as libc::time_t;
    // SAFETY: localtime_r reads `secs` and fills `tm`, both alive for the call.
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    let filled = unsafe { !libc::localtime_r(&secs, &mut tm).is_null() };
    if !filled {
        // Only for a time no calendar holds; UTC's midnight of the epoch stands in.
        return Local { year: 1970, month: 1, day: 1, hour: 0, minute: 0, second: 0, millis: 0 };
    }
    Local {
        year: (tm.tm_year + 1900) as u16,
        month: (tm.tm_mon + 1) as u16,
        day: tm.tm_mday as u16,
        hour: tm.tm_hour as u16,
        minute: tm.tm_min as u16,
        second: tm.tm_sec as u16,
        millis: since.subsec_millis() as u16,
    }
}
