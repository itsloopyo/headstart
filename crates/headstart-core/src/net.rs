// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's only web requests: an HTTPS GET through Windows' own WinHTTP, which brings
//! Windows' TLS and proxy settings with it. The Games page uses it to download box
//! art from Steam or the Microsoft Store when the player says yes, and the package store to download packages.

use std::ffi::c_void;
use std::ptr::{null, null_mut};

use windows_sys::Win32::Foundation::GetLastError;
use windows_sys::Win32::Networking::WinHttp::{
    WinHttpCloseHandle, WinHttpConnect, WinHttpOpen, WinHttpOpenRequest, WinHttpQueryDataAvailable, WinHttpQueryHeaders,
    WinHttpReadData, WinHttpReceiveResponse, WinHttpSendRequest, WinHttpSetTimeouts, INTERNET_DEFAULT_HTTPS_PORT,
    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_FLAG_SECURE, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_QUERY_CONTENT_TYPE,
    WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_QUERY_STATUS_CODE,
};

use crate::win::wide;

const ERROR_WINHTTP_HEADER_NOT_FOUND: u32 = 12150;

/// What a GET answered.
#[derive(Debug)]
pub struct Answer {
    pub status: u32,
    /// The Content-Type header, empty when there was none.
    pub content_type: String,
    pub body: Vec<u8>,
}

/// Closes a WinHTTP handle when dropped.
struct Handle(*mut c_void);

impl Handle {
    fn new(h: *mut c_void, what: impl FnOnce() -> String) -> Result<Self, String> {
        if h.is_null() {
            Err(failed(what))
        } else {
            Ok(Handle(h))
        }
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: the handle came from WinHTTP and is closed once.
        unsafe { WinHttpCloseHandle(self.0) };
    }
}

/// The thread's last WinHTTP error, read before `what` is worded.
fn failed(what: impl FnOnce() -> String) -> String {
    // SAFETY: reads the calling thread's last error.
    let code = unsafe { GetLastError() };
    let what = what();
    let meaning = match code {
        12002 => " (the request timed out)",
        12007 => " (the server's name could not be resolved: is this PC online?)",
        12029 => " (no connection could be made to the server)",
        12030 => " (the connection was closed)",
        12175 => " (the server's certificate could not be checked)",
        _ => "",
    };
    format!("{what} failed with WinHTTP error {code}{meaning}")
}

/// GETs `https://<host><path>`, refusing a body over `limit` bytes. Redirects are followed.
/// Only a 200's body is read; any other status comes back with an empty body.
pub fn get(host: &str, path: &str, limit: u64) -> Result<Answer, String> {
    let mut body = Vec::new();
    let head = get_into(host, path, limit, &mut |chunk| {
        body.extend_from_slice(chunk);
        Ok(())
    })?;
    Ok(Answer { status: head.status, content_type: head.content_type, body })
}

/// The status and type of an answer whose body went to a sink.
#[derive(Debug)]
pub struct Head {
    pub status: u32,
    /// The Content-Type header, empty when there was none.
    pub content_type: String,
}

/// [`get`], handing the body to `sink` as it arrives instead of keeping it. An error from
/// `sink` stops the download and is returned. Only a 200's body reaches `sink`, so a page
/// served for a 404 is never taken for the file asked for.
pub fn get_into(host: &str, path: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<Head, String> {
    let agent = wide("Headstart");
    let host_w = wide(host);
    let verb = wide("GET");
    let path_w = wide(path);
    // SAFETY: every pointer passed is a NUL-terminated UTF-16 string that outlives the call,
    // or null where WinHTTP allows it; each handle is closed by `Handle`.
    unsafe {
        let session = Handle::new(WinHttpOpen(agent.as_ptr(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, null(), null(), 0), || "opening WinHTTP".into())?;
        // Resolve, connect, send and receive, in milliseconds.
        if WinHttpSetTimeouts(session.0, 10_000, 10_000, 10_000, 15_000) == 0 {
            return Err(failed(|| "setting WinHTTP's timeouts".into()));
        }
        let connection = Handle::new(WinHttpConnect(session.0, host_w.as_ptr(), INTERNET_DEFAULT_HTTPS_PORT, 0), || format!("connecting to {host}"))?;
        let request = Handle::new(
            WinHttpOpenRequest(connection.0, verb.as_ptr(), path_w.as_ptr(), null(), null(), null(), WINHTTP_FLAG_SECURE),
            || format!("opening a request for {path}"),
        )?;
        if WinHttpSendRequest(request.0, null(), 0, null(), 0, 0, 0) == 0 {
            return Err(failed(|| format!("sending the request to {host}")));
        }
        if WinHttpReceiveResponse(request.0, null_mut()) == 0 {
            return Err(failed(|| format!("receiving {host}'s answer")));
        }
        let status = number(request.0, WINHTTP_QUERY_STATUS_CODE)?.ok_or("the answer has no status")?;
        let content_type = header(request.0, WINHTTP_QUERY_CONTENT_TYPE)?;
        if status != 200 {
            return Ok(Head { status, content_type });
        }
        // As text: a 32-bit number would wrap for a file over 4 GiB.
        let length = match header(request.0, WINHTTP_QUERY_CONTENT_LENGTH)?.trim() {
            "" => None,
            text => Some(text.parse::<u64>().map_err(|_| format!("{host} gave a Content-Length of \"{text}\" for {path}"))?),
        };
        let mut buf = vec![0u8; 1 << 16];
        let mut total = 0u64;
        loop {
            let mut available = 0u32;
            if WinHttpQueryDataAvailable(request.0, &mut available) == 0 {
                return Err(failed(|| format!("reading {host}'s answer")));
            }
            if available == 0 {
                break;
            }
            let want = (available as usize).min(buf.len());
            if total + want as u64 > limit {
                return Err(format!("{host} sent more than {limit} bytes for {path}"));
            }
            let mut read = 0u32;
            if WinHttpReadData(request.0, buf.as_mut_ptr().cast(), want as u32, &mut read) == 0 {
                return Err(failed(|| format!("reading {host}'s answer")));
            }
            total += u64::from(read);
            sink(&buf[..read as usize])?;
        }
        if let Some(length) = length.filter(|&n| n != total) {
            return Err(format!("{host} said its answer for {path} is {length} bytes and sent {total}"));
        }
        Ok(Head { status, content_type })
    }
}

/// A numeric header, None when the answer has none.
///
/// # Safety
/// `request` is an open WinHTTP request whose response has been received.
unsafe fn number(request: *mut c_void, which: u32) -> Result<Option<u32>, String> {
    let mut value = 0u32;
    let mut size = std::mem::size_of::<u32>() as u32;
    if WinHttpQueryHeaders(request, which | WINHTTP_QUERY_FLAG_NUMBER, null(), (&raw mut value).cast(), &mut size, null_mut()) == 0 {
        if GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND {
            return Ok(None);
        }
        return Err(failed(|| "reading a header of the answer".into()));
    }
    Ok(Some(value))
}

/// A text header, empty when the answer has none.
///
/// # Safety
/// `request` is an open WinHTTP request whose response has been received.
unsafe fn header(request: *mut c_void, which: u32) -> Result<String, String> {
    const ERROR_INSUFFICIENT_BUFFER: u32 = 122;
    let mut bytes = 0u32;
    // The first call asks only for the size.
    if WinHttpQueryHeaders(request, which, null(), null_mut(), &mut bytes, null_mut()) == 0 {
        match GetLastError() {
            ERROR_WINHTTP_HEADER_NOT_FOUND => return Ok(String::new()),
            ERROR_INSUFFICIENT_BUFFER => {}
            _ => return Err(failed(|| "reading a header of the answer".into())),
        }
    }
    let mut buf = vec![0u16; (bytes as usize).div_ceil(2)];
    if WinHttpQueryHeaders(request, which, null(), buf.as_mut_ptr().cast(), &mut bytes, null_mut()) == 0 {
        return Err(failed(|| "reading a header of the answer".into()));
    }
    buf.truncate(bytes as usize / 2);
    Ok(String::from_utf16_lossy(&buf))
}
