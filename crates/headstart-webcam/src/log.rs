// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The webcam's own log, a file in Headstart's logs folder: what the camera reports besides
//! its pictures, a stretch with no picture, and each time the session opens, reopens or
//! stops. Sessions append to it, so the one that went wrong is still there after Auto webcam
//! starts the next. Once it passes [`KEEP_BYTES`] it is moved to `<name>.prev.log`, replacing
//! the one there, and a new one is started; where the move fails, it goes on growing.
//!
//! A line that cannot be written does not stop the thread that wrote it, which may be
//! Media Foundation's: the failure is kept, no line is written after it, and the session
//! ends on it through [`Log::check`].

use std::fmt::Display;
use std::fs::{File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};


const KEEP_BYTES: u64 = 1 << 20;

struct Inner {
    path: PathBuf,
    file: File,
    bytes: u64,
    failed: Option<String>,
}

/// The open log, shared by the session and Media Foundation's threads.
#[derive(Clone)]
pub struct Log(Arc<Mutex<Inner>>);

impl Log {
    pub fn open(path: &Path) -> Result<Log, String> {
        let dir = path.parent().expect("the webcam log's path names its folder");
        std::fs::create_dir_all(dir).map_err(|e| format!("making the folder for the webcam log {}: {e}", path.display()))?;
        let bytes = match std::fs::metadata(path) {
            Ok(m) => m.len(),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => 0,
            Err(e) => return Err(format!("reading the size of the webcam log {}: {e}", path.display())),
        };
        let (file, bytes) = if bytes > KEEP_BYTES { (set_aside(path)?, 0) } else { (append(path)?, bytes) };
        Ok(Log(Arc::new(Mutex::new(Inner { path: path.to_path_buf(), file, bytes, failed: None }))))
    }

    /// Appends one line, with the local time in front.
    pub fn line(&self, text: impl Display) {
        let mut inner = self.0.lock().expect("the webcam log");
        if inner.failed.is_some() {
            return;
        }
        let t = local_time();
        let line = format!("[{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}] {text}\r\n", t[0], t[1], t[2], t[3], t[4], t[5], t[6]);
        if let Err(e) = inner.file.write_all(line.as_bytes()) {
            inner.failed = Some(format!("writing the webcam log {}: {e}", inner.path.display()));
            return;
        }
        inner.bytes += line.len() as u64;
        if inner.bytes > KEEP_BYTES {
            inner.bytes = 0;
            match set_aside(&inner.path) {
                Ok(file) => inner.file = file,
                // The log goes on in the file it has, which another program may hold open,
                // and the set aside is tried again after another KEEP_BYTES.
                Err(e) => {
                    let note = format!("[the log stays in this file: {e}]\r\n");
                    if let Err(e) = inner.file.write_all(note.as_bytes()) {
                        inner.failed = Some(format!("writing the webcam log {}: {e}", inner.path.display()));
                    }
                }
            }
        }
    }

    /// The first line that could not be written, as an error.
    pub fn check(&self) -> Result<(), String> {
        match &self.0.lock().expect("the webcam log").failed {
            Some(e) => Err(e.clone()),
            None => Ok(()),
        }
    }
}

fn append(path: &Path) -> Result<File, String> {
    OpenOptions::new().create(true).append(true).open(path).map_err(|e| format!("opening the webcam log {}: {e}", path.display()))
}

/// Moves the log to its `.prev.log` name and starts a new one.
fn set_aside(path: &Path) -> Result<File, String> {
    std::fs::rename(path, previous(path)).map_err(|e| format!("setting aside the webcam log {}: {e}", path.display()))?;
    append(path)
}

/// `webcam.log` set aside as `webcam.prev.log`.
pub fn previous(path: &Path) -> PathBuf {
    let stem = path.file_stem().expect("the webcam log's path names a file").to_string_lossy();
    path.with_file_name(format!("{stem}.prev.log"))
}

/// Now in local time: year, month, day, hour, minute, second, millisecond.
#[cfg(windows)]
fn local_time() -> [u16; 7] {
    // SAFETY: no arguments; it cannot fail.
    let t = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
    [t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds]
}

/// Now in local time: year, month, day, hour, minute, second, millisecond.
#[cfg(not(windows))]
fn local_time() -> [u16; 7] {
    let since = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    let secs = since.as_secs() as libc::time_t;
    // SAFETY: localtime_r reads `secs` and fills `tm`, both alive for the call.
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    if unsafe { libc::localtime_r(&secs, &mut tm) }.is_null() {
        return [1970, 1, 1, 0, 0, 0, 0];
    }
    [(tm.tm_year + 1900) as u16, (tm.tm_mon + 1) as u16, tm.tm_mday as u16, tm.tm_hour as u16, tm.tm_min as u16, tm.tm_sec as u16, since.subsec_millis() as u16]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines_are_appended_across_opens_and_a_long_log_is_set_aside() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("logs").join("webcam.log");
        Log::open(&path).unwrap().line("first session");
        Log::open(&path).unwrap().line("second session");
        let text = std::fs::read_to_string(&path).unwrap();
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines.len(), 2, "{text}");
        assert!(lines[0].ends_with("] first session") && lines[1].ends_with("] second session"), "{text}");
        assert!(lines[0].starts_with('[') && lines[0].as_bytes()[24] == b']', "{text}");

        std::fs::write(&path, vec![b'x'; KEEP_BYTES as usize + 1]).unwrap();
        let log = Log::open(&path).unwrap();
        log.line("after the set aside");
        assert_eq!(std::fs::metadata(previous(&path)).unwrap().len(), KEEP_BYTES + 1);
        assert!(std::fs::read_to_string(&path).unwrap().ends_with("] after the set aside\r\n"));
        assert_eq!(log.check(), Ok(()));
    }

    #[test]
    fn a_log_that_grows_past_the_limit_while_open_is_set_aside() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("webcam.log");
        let log = Log::open(&path).unwrap();
        let long = "y".repeat(1000);
        let mut written = 0;
        while !previous(&path).exists() {
            log.line(&long);
            written += 1;
            assert!(written < 2000, "the log was never set aside");
        }
        log.line("the next line");
        assert!(std::fs::metadata(previous(&path)).unwrap().len() > KEEP_BYTES);
        assert!(std::fs::read_to_string(&path).unwrap().ends_with("] the next line\r\n"));
        assert_eq!(log.check(), Ok(()));
    }
}
