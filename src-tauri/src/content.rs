// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Content releases (headstart-core's content): an installed Headstart downloads the profiles
//! and engines the catalog names for its version and uses them at once, with no restart. A
//! game that has a backend loaded keeps the one it has: the folder it came from stays until a
//! start of Headstart with no such game running.

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};

use headstart_core::content::{self, Failed, Set};
use headstart_core::game_files::Known;
use headstart_core::locale::Msg;
use headstart_core::manifest::Backends;
use headstart_core::msg;
use headstart_core::package::store::Web;
use headstart_core::package::Content;
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};

use crate::games::Loaded;
use crate::packages::Packages;
use crate::update::{self, Updates};
use crate::{applog, App};

const LOOK_EVERY: Duration = Duration::from_secs(30);
const LOOK_FOR_CATALOG_EVERY: Duration = Duration::from_secs(1);
const DOWNLOAD_AGAIN_AFTER: Duration = Duration::from_secs(10 * 60);

/// Where a content release stands, for the Settings page.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum Phase {
    /// Nothing to say: the content in use is the newest, or none is known of.
    Settled,
    /// Not downloaded: updating automatically is off.
    Available,
    Downloading { done: u64, total: u64 },
    DownloadFailed { why: Msg },
    /// Downloaded, and not something this Headstart can use.
    Unusable { why: Msg },
    /// The set in use before did not load as Headstart started.
    Dropped { why: Msg },
}

struct ContentState {
    /// The `backend` folder this copy of Headstart was installed with.
    installed: PathBuf,
    active: Mutex<Option<Set>>,
    phase: Mutex<Phase>,
    /// The revision not tried again until Headstart starts again, or the player asks.
    stopped: Mutex<Option<u64>>,
    download_again: Mutex<Option<Instant>>,
    /// Held through a look at the catalog, so there is one download at a time.
    working: Mutex<()>,
}

impl ContentState {
    fn set(&self, phase: Phase) {
        *self.phase.lock() = phase;
    }
}

fn root() -> Result<PathBuf, String> {
    Ok(Known::from_os().map_err(|e| e.to_string())?.content())
}

fn version(app: &AppHandle) -> String {
    app.package_info().version.to_string()
}

/// The backends Headstart starts with: the content set it downloaded for this version and
/// this copy, or the ones in `installed` where there is none or it does not load.
pub fn start(app: &AppHandle, installed: &Path) -> Result<Arc<Backends>, String> {
    let mut phase = Phase::Settled;
    let mut stopped = None;
    let mut active = None;
    let mut loaded = None;
    let mut drop_it = |why: String| {
        applog::line(&format!("content: the downloaded backends do not load, so HeadStart uses its own: {why}"));
        phase = Phase::Dropped { why: why.into() };
    };
    match root().and_then(|root| content::active(&root, &version(app), installed).map_err(|e| e.to_string())) {
        Ok(None) => {}
        Ok(Some(set)) => match Backends::load(&set.backend()) {
            Ok(b) => {
                loaded = Some(b);
                active = Some(set);
            }
            Err(e) => {
                stopped = Some(set.marker.revision);
                drop_it(e.to_string());
            }
        },
        Err(e) => drop_it(e),
    }
    app.manage(ContentState {
        installed: installed.to_path_buf(),
        active: Mutex::new(active),
        phase: Mutex::new(phase),
        stopped: Mutex::new(stopped),
        download_again: Mutex::new(None),
        working: Mutex::new(()),
    });
    match loaded {
        Some(b) => Ok(Arc::new(b)),
        None => Backends::load(installed).map(Arc::new).map_err(|e| e.to_string()),
    }
}

/// Deletes the sets no longer in use, unless a running game has a backend loaded.
fn tidy(app: &AppHandle) -> Result<(), String> {
    if let Some(game) = update::game_with_backend()? {
        applog::line(&format!("content: {} has a backend loaded, so what was downloaded before is kept until the next start", game.name));
        return Ok(());
    }
    let state = app.state::<ContentState>();
    let _working = state.working.lock();
    let keep = state.active.lock().as_ref().map(|s| s.dir.clone());
    content::tidy(&root()?, keep.as_deref()).map_err(|e| e.to_string())
}

/// Follows the catalog from a thread of its own, in a copy that updates itself. Called once the
/// catalog's own state is there.
pub fn watch(app: &AppHandle) -> Result<(), String> {
    if !app.state::<Updates>().installed() {
        return Ok(());
    }
    let handle = app.clone();
    std::thread::Builder::new()
        .name("content".into())
        .spawn(move || {
            if let Err(e) = tidy(&handle) {
                applog::line(&format!("content: deleting what is no longer used: {e}"));
            }
            loop {
                match step(&handle, false) {
                    Ok(()) => applog::settled("content"),
                    Err(e) => applog::line_when_changed("content", &format!("content: {e}")),
                }
                let checked = handle.state::<Packages>().catalog().is_some();
                std::thread::sleep(if checked { LOOK_EVERY } else { LOOK_FOR_CATALOG_EVERY });
            }
        })
        .map_err(|e| format!("starting the content thread: {e}"))?;
    Ok(())
}

pub fn phase(app: &AppHandle) -> Phase {
    app.state::<ContentState>().phase.lock().clone()
}

#[derive(Debug, PartialEq, Eq)]
enum Next {
    Settle,
    Keep,
    Offer,
    Download,
}

struct Facts {
    /// The revision in use.
    active: Option<u64>,
    /// The one the catalog names.
    named: u64,
    /// The one not to try again.
    stopped: Option<u64>,
    retry_due: bool,
    automatic: bool,
    /// The player asked.
    asked: bool,
}

fn next(f: &Facts) -> Next {
    if f.active.is_some_and(|a| a >= f.named) {
        return Next::Settle;
    }
    if f.asked {
        return Next::Download;
    }
    if f.stopped == Some(f.named) || !f.retry_due {
        return Next::Keep;
    }
    if f.automatic { Next::Download } else { Next::Offer }
}

/// Brings the content in use in line with what the catalog names.
fn step(app: &AppHandle, asked: bool) -> Result<(), String> {
    let state = app.state::<ContentState>();
    let _working = state.working.lock();
    let Some(catalog) = app.state::<Packages>().catalog() else { return Ok(()) };
    let content = match &catalog.content {
        None => None,
        Some(Err(why)) => return Err(why.clone()),
        Some(Ok(content)) => Some(content),
    };
    // A content release is for one version only: the catalog's is the newest one's.
    let Some(content) = content.filter(|c| c.app == version(app)) else {
        if asked || !matches!(*state.phase.lock(), Phase::Dropped { .. }) {
            state.set(Phase::Settled);
        }
        return Ok(());
    };
    let automatic = app.state::<App>().settings_with(|f| f.update_automatically())?;
    let facts = Facts {
        active: state.active.lock().as_ref().map(|s| s.marker.revision),
        named: content.revision,
        stopped: *state.stopped.lock(),
        retry_due: state.download_again.lock().is_none_or(|at| Instant::now() >= at),
        automatic,
        asked,
    };
    match next(&facts) {
        Next::Keep => {}
        Next::Settle => {
            // What Dropped says holds until the next start.
            if !matches!(*state.phase.lock(), Phase::Dropped { .. }) {
                state.set(Phase::Settled);
            }
        }
        Next::Offer => {
            // A failure the player has not answered says more.
            if matches!(*state.phase.lock(), Phase::Settled) {
                state.set(Phase::Available);
            }
        }
        Next::Download => download(app, content)?,
    }
    Ok(())
}

fn download(app: &AppHandle, content: &Content) -> Result<(), String> {
    let state = app.state::<ContentState>();
    let updates = app.state::<Updates>();
    let revision = content.revision;
    let active = state.active.lock().clone();
    let root = root()?;
    state.set(Phase::Downloading { done: 0, total: 1 });
    let made = content::install(&Web, &root, content, &state.installed, active.as_ref(), || updates.hold_install(), &mut |p| {
        state.set(Phase::Downloading { done: p.done, total: p.total });
    });
    match made {
        Ok((set, backends)) => {
            *state.active.lock() = Some(set);
            *state.stopped.lock() = None;
            *state.download_again.lock() = None;
            *app.state::<Loaded>().0.lock() = Ok(Arc::new(backends));
            // Auto head tracking looks again at a game that had no profile a moment ago.
            app.state::<App>().auto_done.lock().retain(|_, note| *note != Some(msg!("auto.untested")));
            state.set(Phase::Settled);
            applog::line(&format!("content: revision {revision} of HeadStart {}'s content is in use", content.app));
            app.emit("games-changed", ()).map_err(|e| format!("telling HeadStart's window its games changed: {e}"))?;
        }
        Err(Failed::Later(e)) => {
            applog::line(&format!("content: revision {revision} was not downloaded: {e}"));
            *state.download_again.lock() = Some(Instant::now() + DOWNLOAD_AGAIN_AFTER);
            state.set(Phase::DownloadFailed { why: e.into() });
        }
        Err(Failed::Bad(e)) => {
            applog::line(&format!("content: revision {revision} is not usable: {e}"));
            *state.stopped.lock() = Some(revision);
            state.set(Phase::Unusable { why: e.into() });
        }
    }
    Ok(())
}

/// The player's Download with updating automatically off, and Try again after a failure.
#[tauri::command]
pub async fn download_content(app: AppHandle) -> Result<update::UpdateView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        if !app.state::<Updates>().installed() {
            return Err("this copy of HeadStart does not update itself".to_string());
        }
        step(&app, true)?;
        Ok(update::update_state(app))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;

    const FACTS: Facts = Facts { active: Some(1), named: 2, stopped: None, retry_due: true, automatic: true, asked: false };

    #[test]
    fn a_newer_revision_is_downloaded_and_an_older_one_never() {
        assert_eq!(next(&FACTS), Next::Download);
        assert_eq!(next(&Facts { active: None, ..FACTS }), Next::Download);
        assert_eq!(next(&Facts { active: Some(2), ..FACTS }), Next::Settle);
        assert_eq!(next(&Facts { active: Some(3), asked: true, ..FACTS }), Next::Settle);
    }

    #[test]
    fn with_updating_automatically_off_it_is_offered_and_waits_for_the_player() {
        let off = Facts { automatic: false, ..FACTS };
        assert_eq!(next(&off), Next::Offer);
        assert_eq!(next(&Facts { asked: true, ..off }), Next::Download);
    }

    #[test]
    fn a_revision_that_failed_waits() {
        assert_eq!(next(&Facts { retry_due: false, ..FACTS }), Next::Keep);
        assert_eq!(next(&Facts { stopped: Some(2), ..FACTS }), Next::Keep);
        assert_eq!(next(&Facts { stopped: Some(2), retry_due: false, asked: true, ..FACTS }), Next::Download, "the player's Try again");
        assert_eq!(next(&Facts { stopped: Some(1), ..FACTS }), Next::Download, "a later one is another matter");
    }
}
