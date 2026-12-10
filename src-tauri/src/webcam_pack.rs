// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The webcam tracker's library and models. A release does not carry them: it is built with
//! the address, hash and size of a pack of them (HEADSTART_WEBCAM_PACK, which build.rs checks),
//! and downloads that once, whatever the player's setting for updates. Any other build carries
//! them as resources.

use std::path::{Path, PathBuf};
use std::time::Duration;

use headstart_core::content;
use headstart_core::game_files::Known;
use headstart_core::locale::Msg;
use headstart_core::msg;
use headstart_core::package::store::Web;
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

/// The folder the tracker was downloaded to, or why it is not there yet. None in a build that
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

/// Downloads the tracker now where it is not there.
pub fn try_again() {
    AGAIN.notify_all();
}

/// Downloads the tracker from a thread of its own, and again whenever it goes missing.
pub fn start() -> Result<(), String> {
    let Some(pack) = pack()? else { return Ok(()) };
    let root = root()?;
    std::thread::Builder::new()
        .name("webcam pack".into())
        .spawn(move || {
            if let Err(e) = content::tidy_webcams(&root, &pack) {
                applog::line(&format!("webcam: deleting the trackers no longer used: {e}"));
            }
            loop {
                if !whole(&content::webcam_dir(&root, &pack)) {
                    download(&root, &pack);
                }
                AGAIN.wait_for(&mut STATE.lock(), AGAIN_AFTER);
            }
        })
        .map_err(|e| format!("starting the webcam pack thread: {e}"))?;
    Ok(())
}

fn download(root: &Path, pack: &Download) {
    let at = |percent| *STATE.lock() = State::Downloading { percent };
    at(0);
    let mut done = 0;
    let got = content::install_webcam(&Web, root, pack, &mut |n| {
        done += n;
        at(done * 100 / pack.size);
    });
    match got {
        Ok(()) => applog::line("webcam: the tracker is downloaded"),
        Err(e) => {
            applog::line(&format!("webcam: the tracker was not downloaded: {e}"));
            *STATE.lock() = State::Failed { why: e.to_string() };
        }
    }
}
