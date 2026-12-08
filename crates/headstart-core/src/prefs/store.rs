// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Reads and checked writes of an options file. A write goes to a new temporary beside the
//! file, which then takes the file's place in one rename, and only while the file still holds
//! the bytes the caller read: a game starting meanwhile reads the old file or the new one,
//! never half of either. The check and the rename are two steps, so a program writing the
//! file between them is overwritten; Headstart's own writes are serialised by `WRITING`.

use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use sha2::{Digest, Sha256};

/// Held from reading a file to replacing it, so two of Headstart's own writes from the same
/// read cannot both pass the check.
pub(crate) static WRITING: Mutex<()> = Mutex::new(());

#[derive(Debug)]
pub enum WriteError {
    /// The file no longer holds the bytes the write was planned from. Nothing was written.
    Changed,
    Io {
        what: String,
        source: io::Error,
    },
}

impl std::fmt::Display for WriteError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            WriteError::Changed => f.write_str("the file changed since it was read, so nothing was written"),
            WriteError::Io { what, source } => write!(f, "{what}: {source}"),
        }
    }
}

/// The SHA-256 of a file's bytes in lower-case hex, which a view hands back with its edits.
pub fn identity(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

/// The file's bytes, or `None` when there is no file.
pub fn read(path: &Path) -> Result<Option<Vec<u8>>, WriteError> {
    match std::fs::read(path) {
        Ok(bytes) => Ok(Some(bytes)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(WriteError::Io { what: format!("reading {}", path.display()), source: e }),
    }
}

fn temporary(path: &Path) -> PathBuf {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let name = path.file_name().expect("an options file path names a file").to_string_lossy();
    path.with_file_name(format!("{name}.tmp-{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed)))
}

/// Puts `bytes` at `path` when it holds `expected` (`None`: when there is no file).
pub fn write_checked(path: &Path, expected: Option<&[u8]>, bytes: &[u8]) -> Result<(), WriteError> {
    write_checked_waiting(path, expected, bytes, RENAME_WAIT)
}

fn write_checked_waiting(path: &Path, expected: Option<&[u8]>, bytes: &[u8], wait: Duration) -> Result<(), WriteError> {
    if read(path)?.as_deref() != expected {
        return Err(WriteError::Changed);
    }
    let tmp = temporary(path);
    let fail = |what: String| move |source: io::Error| WriteError::Io { what, source };
    let filled = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp)
        .map_err(fail(format!("creating {}", tmp.display())))
        .and_then(|mut f| {
            f.write_all(bytes).and_then(|()| f.sync_all()).map_err(fail(format!("writing {}", tmp.display())))
        });
    let committed = filled.and_then(|()| {
        let replace = expected.is_some();
        let started = Instant::now();
        loop {
            if read(path)?.as_deref() != expected {
                return Err(WriteError::Changed);
            }
            match rename(&tmp, path, replace) {
                Ok(()) => return Ok(()),
                Err(e) if !replace && e.kind() == io::ErrorKind::AlreadyExists => return Err(WriteError::Changed),
                Err(e) if held_open(&e) && started.elapsed() < wait => {
                    #[cfg(test)]
                    tests::HELD_WAITS.lock().unwrap().push(path.to_path_buf());
                    std::thread::sleep(RENAME_STEP);
                }
                Err(e) if held_open(&e) => {
                    return Err(WriteError::Io {
                        what: format!(
                            "moving {} to {} was still refused after {:?}: one of them is open in another program, or the file is read-only",
                            tmp.display(),
                            path.display(),
                            started.elapsed()
                        ),
                        source: e,
                    })
                }
                Err(e) => {
                    return Err(WriteError::Io {
                        what: format!("moving {} to {}", tmp.display(), path.display()),
                        source: e,
                    })
                }
            }
        }
    });
    let Err(failed) = committed else { return Ok(()) };
    match std::fs::remove_file(&tmp) {
        Ok(()) => Err(failed),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Err(failed),
        Err(e) => Err(WriteError::Io {
            what: format!("removing {} after a failed write ({failed})", tmp.display()),
            source: e,
        }),
    }
}

/// How long a rename refused because the file is held open is tried again, and how often. A
/// game's backend reading the file it watches, or a virus scanner looking at the file just
/// renamed into place, holds it for a few milliseconds, and MoveFileExW cannot replace a file
/// any handle is open on, whatever its sharing: without this a slider's last value was lost.
const RENAME_WAIT: Duration = Duration::from_millis(2000);
const RENAME_STEP: Duration = Duration::from_millis(10);

/// ERROR_ACCESS_DENIED or ERROR_SHARING_VIOLATION from a rename over a file that is open.
#[cfg(windows)]
fn held_open(e: &io::Error) -> bool {
    const ERROR_ACCESS_DENIED: i32 = 5;
    const ERROR_SHARING_VIOLATION: i32 = 32;
    matches!(e.raw_os_error(), Some(ERROR_ACCESS_DENIED | ERROR_SHARING_VIOLATION))
}

#[cfg(not(windows))]
fn held_open(_: &io::Error) -> bool {
    false
}

/// `MoveFileExW`, which fails with `ERROR_ALREADY_EXISTS` when `replace` is false and `to`
/// exists, so a file another program created first is never overwritten.
#[cfg(windows)]
fn rename(from: &Path, to: &Path, replace: bool) -> io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_REPLACE_EXISTING, MOVEFILE_WRITE_THROUGH};
    let wide = |p: &Path| -> Vec<u16> { p.as_os_str().encode_wide().chain(std::iter::once(0)).collect() };
    let flags = MOVEFILE_WRITE_THROUGH | if replace { MOVEFILE_REPLACE_EXISTING } else { 0 };
    if unsafe { MoveFileExW(wide(from).as_ptr(), wide(to).as_ptr(), flags) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

/// A link refuses an existing name; the temporary is then removed by its own name.
#[cfg(not(windows))]
fn rename(from: &Path, to: &Path, replace: bool) -> io::Result<()> {
    if replace {
        return std::fs::rename(from, to);
    }
    std::fs::hard_link(from, to)?;
    std::fs::remove_file(from)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch() -> tempfile::TempDir {
        tempfile::tempdir().unwrap()
    }

    #[test]
    fn creates_only_where_no_file_is() {
        let dir = scratch();
        let path = dir.path().join("a.ini");
        write_checked(&path, None, b"one").unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"one");
        assert!(matches!(write_checked(&path, None, b"two"), Err(WriteError::Changed)));
        assert_eq!(std::fs::read(&path).unwrap(), b"one");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary is left");
    }

    #[test]
    fn replaces_only_the_bytes_it_was_given() {
        let dir = scratch();
        let path = dir.path().join("a.ini");
        std::fs::write(&path, b"one").unwrap();
        assert!(matches!(write_checked(&path, Some(b"other"), b"two"), Err(WriteError::Changed)));
        write_checked(&path, Some(b"one"), b"two").unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"two");
        assert!(matches!(write_checked(&dir.path().join("b.ini"), Some(b"x"), b"y"), Err(WriteError::Changed)));
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary is left");
    }

    /// Each target a rename found held open and is waiting on, so a test can release its hold
    /// only once the write is known to be waiting.
    pub(super) static HELD_WAITS: Mutex<Vec<PathBuf>> = Mutex::new(Vec::new());

    #[cfg(windows)]
    fn waiting_on(path: &Path) -> bool {
        HELD_WAITS.lock().unwrap().iter().any(|p| p == path)
    }

    // A backend reading the file it watches, or a scanner, holds it open for a moment: the
    // rename waits for it instead of failing the write. MoveFileExW refuses a target any handle
    // is open on, so the hold is let go only after the write has been refused and is waiting.
    // The long wait keeps a loaded machine (a starved thread, a queued virus scan) from
    // failing it; a write that works returns as soon as the hold goes.
    #[cfg(windows)]
    #[test]
    fn a_file_held_open_for_a_moment_is_still_replaced() {
        let dir = scratch();
        let path = dir.path().join("a.ini");
        std::fs::write(&path, b"one").unwrap();
        let held = std::fs::File::open(&path).unwrap();
        let writer = {
            let path = path.clone();
            std::thread::spawn(move || write_checked_waiting(&path, Some(b"one"), b"two", Duration::from_secs(60)))
        };
        while !waiting_on(&path) {
            assert!(!writer.is_finished(), "the write ended before it was seen waiting: {:?}", writer.join().unwrap());
            std::thread::sleep(Duration::from_millis(1));
        }
        drop(held);
        writer.join().unwrap().unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"two");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary is left");
    }

    #[cfg(windows)]
    #[test]
    fn a_file_that_stays_open_fails_the_write_after_the_wait() {
        let dir = scratch();
        let path = dir.path().join("a.ini");
        std::fs::write(&path, b"one").unwrap();
        let held = std::fs::File::open(&path).unwrap();
        let wait = Duration::from_millis(100);
        let started = Instant::now();
        let failed = write_checked_waiting(&path, Some(b"one"), b"two", wait).unwrap_err();
        assert!(started.elapsed() >= wait, "gave up after {:?}", started.elapsed());
        let WriteError::Io { what, source } = &failed else { panic!("expected an Io error, got {failed}") };
        assert!(held_open(source), "{failed}");
        assert!(what.contains("still refused after"), "{failed}");
        drop(held);
        assert_eq!(std::fs::read(&path).unwrap(), b"one");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "the temporary is removed");
    }

    #[cfg(not(windows))]
    #[test]
    fn a_file_held_open_is_replaced() {
        let dir = scratch();
        let path = dir.path().join("a.ini");
        std::fs::write(&path, b"one").unwrap();
        let _held = std::fs::File::open(&path).unwrap();
        write_checked(&path, Some(b"one"), b"two").unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"two");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary is left");
    }

    #[test]
    fn identity_is_the_sha256_of_the_bytes() {
        assert_eq!(identity(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }
}
