// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's own log, `headstart.log` in its logs folder beside the games' logs: what the app
//! did that a player cannot see happen, such as updating itself, what Play did with a game and
//! what the auto webcam did. A release build has no console, so this file is the only record. Runs append to it; one that
//! has passed [`KEEP_BYTES`] when Headstart starts is moved to `headstart.prev.log` first.

use std::collections::BTreeMap;
use std::fs::{File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

use headstart_core::game_files::Known;
use parking_lot::Mutex;

const KEEP_BYTES: u64 = 1 << 20;

static LOG: OnceLock<Mutex<File>> = OnceLock::new();
/// Why the log could not be opened or written, the first time it could not: the Settings page shows it.
static PROBLEM: Mutex<Option<String>> = parking_lot::const_mutex(None);
/// The last line each source that retries wrote, by source.
static LAST: Mutex<BTreeMap<String, String>> = parking_lot::const_mutex(BTreeMap::new());

/// `headstart.log` in the logs folder under `known`.
pub fn path(known: &Known) -> PathBuf {
    known.logs().join("headstart.log")
}

/// The file at `path`, open to append; a long one is set aside as `<name>.prev.log` first.
fn open_at(path: &Path) -> Result<File, String> {
    let dir = path.parent().ok_or_else(|| format!("{} names no folder", path.display()))?;
    std::fs::create_dir_all(dir).map_err(|e| format!("making {}: {e}", dir.display()))?;
    match std::fs::metadata(path) {
        Ok(m) if m.len() > KEEP_BYTES => {
            let previous = path.with_extension("prev.log");
            std::fs::rename(path, &previous).map_err(|e| format!("moving {} to {}: {e}", path.display(), previous.display()))?;
        }
        Ok(_) => {}
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(format!("reading the size of {}: {e}", path.display())),
    }
    OpenOptions::new().create(true).append(true).open(path).map_err(|e| format!("opening {}: {e}", path.display()))
}

fn opened() -> Result<(), String> {
    let known = Known::from_os().map_err(|e| e.to_string())?;
    let file = open_at(&path(&known))?;
    LOG.set(Mutex::new(file)).map_err(|_| "HeadStart's log was opened twice".to_string())
}

/// Opens Headstart's log. Called once, as Headstart starts; why it could not is kept for [`problem`].
pub fn open() {
    if let Err(e) = opened() {
        PROBLEM.lock().get_or_insert(e);
    }
}

fn stamped(text: &str) -> String {
    let t = crate::clock::now();
    format!("[{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}] {text}\r\n", t.year, t.month, t.day, t.hour, t.minute, t.second, t.millis)
}

fn write(text: &str) -> Result<(), String> {
    let log = LOG.get().ok_or("HeadStart's log is not open")?;
    log.lock().write_all(stamped(text).as_bytes()).map_err(|e| format!("writing HeadStart's log: {e}"))
}

/// Appends one line, with the local time in front. A debug build prints it too. Why a line could
/// not be written is kept for [`problem`].
pub fn line(text: &str) {
    if cfg!(debug_assertions) {
        eprintln!("headstart: {text}");
    }
    if let Err(e) = write(text) {
        eprintln!("headstart: {e}");
        PROBLEM.lock().get_or_insert(e);
    }
}

/// [`line`] for a fault `source` meets again at every retry: written when it differs from the
/// last line `source` wrote, so a fault that stays is logged once.
pub fn line_when_changed(source: &str, text: &str) {
    {
        let mut last = LAST.lock();
        if last.get(source).is_some_and(|l| l == text) {
            return;
        }
        last.insert(source.to_string(), text.to_string());
    }
    line(text);
}

/// `source` is past its fault: the same fault again is logged again.
pub fn settled(source: &str) {
    LAST.lock().remove(source);
}

/// Why the log could not be opened or written, the first time it could not.
pub fn problem() -> Option<String> {
    PROBLEM.lock().clone()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn runs_append_and_a_long_log_is_set_aside_at_the_next_start() {
        let tmp = std::env::temp_dir().join(format!("headstart-applog-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&tmp);
        let path = tmp.join("logs").join("headstart.log");
        open_at(&path).unwrap().write_all(stamped("first").as_bytes()).unwrap();
        open_at(&path).unwrap().write_all(stamped("second").as_bytes()).unwrap();
        let text = std::fs::read_to_string(&path).unwrap();
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines.len(), 2, "{text}");
        assert!(lines[0].starts_with("[20") && lines[0].ends_with("] first") && lines[1].ends_with("] second"), "{text}");

        std::fs::write(&path, vec![b'x'; KEEP_BYTES as usize + 1]).unwrap();
        open_at(&path).unwrap().write_all(stamped("third").as_bytes()).unwrap();
        assert!(std::fs::read_to_string(&path).unwrap().ends_with("] third\r\n"));
        assert_eq!(std::fs::metadata(tmp.join("logs").join("headstart.prev.log")).unwrap().len(), KEEP_BYTES + 1);
        std::fs::remove_dir_all(&tmp).unwrap();
    }
}
