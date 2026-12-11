// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The webcam tracker's library and models. A release is built with the address, hash and size
//! of a pack of them (HEADSTART_WEBCAM_PACK, which build.rs checks), and unpacks it into a
//! folder of its own. Its full installer, the one people download, carries that pack as the
//! resource webcam.pack. The one that updates install does not, and Headstart downloads the pack
//! when it is another one, whatever the player's setting for updates. Any other build carries the
//! files themselves as resources.

use std::path::{Path, PathBuf};
use std::time::Duration;

use tauri::{AppHandle, Manager};

use headstart_core::content;
use headstart_core::game_files::Known;
use headstart_core::locale::Msg;
use headstart_core::msg;
use headstart_core::package::store::{OnDisk, Source, Web};
use headstart_core::package::Download;
use parking_lot::{Condvar, Mutex};

use crate::{applog, webcam};

const PACK: Option<&str> = option_env!("HEADSTART_WEBCAM_PACK");
const AGAIN_AFTER: Duration = Duration::from_secs(10 * 60);

enum State {
    Downloading { percent: u64 },
    Failed { why: String },
}

static STATE: Mutex<State> = Mutex::new(State::Downloading { percent: 0 });
static AGAIN: Condvar = Condvar::new();

fn pack() -> Result<Option<Download>, String> {
    PACK.map(|p| serde_json::from_str(p).map_err(|e| format!("the webcam pack this HeadStart was built with: {e}"))).transpose()
}

fn root() -> Result<PathBuf, String> {
    Ok(Known::from_os().map_err(|e| e.to_string())?.content())
}

/// Whether the tracker in `dir` can start: antivirus can take its library away later.
fn whole(dir: &Path) -> bool {
    dir.join(webcam::LIBRARY).is_file()
}

/// The folder the tracker is in, or why it is not there yet. None in a build that
/// carries it.
pub fn dir() -> Result<Option<PathBuf>, Msg> {
    let Some(pack) = pack()? else { return Ok(None) };
    let dir = content::webcam_dir(&root()?, &pack);
    if whole(&dir) {
        return Ok(Some(dir));
    }
    Err(match &*STATE.lock() {
        State::Downloading { percent } => msg!("webcam.pack.downloading", percent = percent.to_string()),
        State::Failed { why } => msg!("webcam.pack.failed").because(why),
    })
}

/// Gets the tracker now where it is not there.
pub fn try_again() {
    AGAIN.notify_all();
}

/// Gets the tracker from a thread of its own, and again whenever it goes missing.
pub fn start(app: &AppHandle) -> Result<(), String> {
    let Some(pack) = pack()? else { return Ok(()) };
    let root = root()?;
    let carried = app.path().resolve("webcam.pack", tauri::path::BaseDirectory::Resource).map_err(|e| e.to_string())?;
    std::thread::Builder::new()
        .name("webcam pack".into())
        .spawn(move || {
            if let Err(e) = content::tidy_webcams(&root, &pack) {
                applog::line(&format!("webcam: deleting the trackers no longer used: {e}"));
            }
            loop {
                if !whole(&content::webcam_dir(&root, &pack)) {
                    get(&root, &pack, &carried);
                }
                AGAIN.wait_for(&mut STATE.lock(), AGAIN_AFTER);
            }
        })
        .map_err(|e| format!("starting the webcam pack thread: {e}"))?;
    Ok(())
}

fn get(root: &Path, pack: &Download, carried: &Path) {
    let install = |source: &dyn Source| {
        let at = |percent| *STATE.lock() = State::Downloading { percent };
        at(0);
        let mut done = 0;
        content::install_webcam(source, root, pack, &mut |n| {
            done += n;
            at(done * 100 / pack.size);
        })
    };
    if carried.is_file() {
        match install(&OnDisk(carried)) {
            Ok(()) => return applog::line("webcam: unpacked the tracker the installer carried"),
            Err(e) => applog::line(&format!("webcam: the tracker the installer carried did not unpack, so it is downloaded: {e}")),
        }
    }
    match install(&Web) {
        Ok(()) => applog::line("webcam: the tracker is downloaded"),
        Err(e) => {
            applog::line(&format!("webcam: the tracker was not downloaded: {e}"));
            *STATE.lock() = State::Failed { why: e.to_string() };
        }
    }
}
