// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart updating itself. The signed catalog names Headstart's newest release. An installed
//! release build downloads a newer one's installer as soon as a catalog names it, and runs it
//! at its next start or when the player asks, never under a session in use. On Linux the
//! installer is the .deb, the .rpm or the .tar.gz, whichever the copy came from.
//!
//! Which copies update, and how an installer is run, is `update/windows.rs` and
//! `update/linux.rs`.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

use headstart_core::game_files::Known;
use headstart_core::locale::Msg;
use headstart_core::msg;
use headstart_core::package::store::Web;
use headstart_core::package::{self, sign, AppRelease, Catalog};
use headstart_core::process;
use headstart_core::update::{self, Offer};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Manager};
use tauri_plugin_window_state::{AppHandleExt, StateFlags};

use crate::packages::Packages;
use crate::{applog, relays, startup, tray, App, StoppedForExit};

#[cfg(not(windows))]
#[path = "update/linux.rs"]
mod platform;
#[cfg(windows)]
#[path = "update/windows.rs"]
mod platform;

pub use platform::game_with_backend;
use platform::Installed;

const LOOK_EVERY: Duration = Duration::from_secs(30);
/// Until there is a catalog to look at, so that what it says is known as Headstart opens.
const LOOK_FOR_CATALOG_EVERY: Duration = Duration::from_secs(1);
/// While a game holds the update up, so its button comes back soon after the game closes.
const LOOK_FOR_GAME_EVERY: Duration = Duration::from_secs(2);
const DOWNLOAD_AGAIN_AFTER: Duration = Duration::from_secs(10 * 60);

/// Where Headstart's own update stands, for the Settings page.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum Phase {
    /// A development build, or a copy that was not installed (update/windows.rs, update/linux.rs): it does not update itself.
    NotInstalled,
    /// No catalog has been read yet.
    Unchecked,
    /// The catalog in use names nothing newer than this Headstart.
    UpToDate,
    /// The catalog names a release in a way this Headstart cannot read.
    Unreadable { why: Msg },
    /// Newer, and not downloaded: updating automatically is off.
    Available { version: String },
    Downloading { version: String, done: u64, total: u64 },
    /// Downloaded and checked. It installs at the next start, or now when asked.
    Ready { version: String },
    /// Asked to install, and a game with a Headstart backend loaded is still running.
    Waiting {
        version: String,
        game: String,
        #[serde(skip)]
        pid: u32,
    },
    Installing { version: String },
    DownloadFailed { version: String, why: Msg },
    InstallFailed { version: String, why: Msg },
}

#[derive(Debug, Clone, Serialize)]
pub struct UpdateView {
    /// The version of the Headstart running.
    pub running: String,
    pub phase: Phase,
    /// Where the profiles and engines Headstart downloads stand.
    pub content: crate::content::Phase,
    /// Installing an update asks for the player's password.
    pub asks_password: bool,
    /// What went wrong beside the phase: at start, in the last look at the catalog, or writing
    /// the log.
    pub problem: Option<Msg>,
}

pub struct Updates {
    /// How this Headstart was installed; `None` for one that does not update itself.
    copy: Option<Installed>,
    phase: Mutex<Phase>,
    /// What went wrong as Headstart started; it stands until the next start.
    start_problem: Mutex<Option<Msg>>,
    /// What went wrong the last time the catalog was looked at, cleared by a look that works.
    step_problem: Mutex<Option<Msg>>,
    /// Held through a download or an install, so there is one at a time.
    working: Mutex<()>,
    /// When a download that failed is tried again.
    download_again: Mutex<Option<Instant>>,
    /// The newer version last logged as named by the catalog, so it is logged once.
    named: Mutex<Option<String>>,
    /// The staged installer whose last hash check did not match, so it is not hashed again
    /// every look while it stays the same file.
    mismatched: Mutex<Option<Stamp>>,
}

/// A staged installer as its file stands, and the hash the catalog holds it to.
#[derive(Debug, Clone, PartialEq, Eq)]
struct Stamp {
    path: PathBuf,
    len: u64,
    modified: SystemTime,
    sha256: String,
}

/// `installer`'s stamp, or `None` when its size or modified time cannot be read: then it is
/// hashed, and the hash check says why it cannot be read.
fn stamp(installer: &Path, sha256: &str) -> Option<Stamp> {
    let meta = std::fs::metadata(installer).ok()?;
    Some(Stamp { path: installer.to_path_buf(), len: meta.len(), modified: meta.modified().ok()?, sha256: sha256.to_string() })
}

impl Updates {
    fn new(copy: Option<Installed>, start_problem: Option<Msg>) -> Updates {
        Updates {
            phase: Mutex::new(if copy.is_some() { Phase::Unchecked } else { Phase::NotInstalled }),
            copy,
            start_problem: Mutex::new(start_problem),
            step_problem: Mutex::new(None),
            working: Mutex::new(()),
            download_again: Mutex::new(None),
            named: Mutex::new(None),
            mismatched: Mutex::new(None),
        }
    }

    /// Whether this copy of Headstart was installed and updates itself.
    pub fn installed(&self) -> bool {
        self.copy.is_some()
    }

    /// Keeps the installer from running until what it gives is dropped.
    pub fn hold_install(&self) -> parking_lot::MutexGuard<'_, ()> {
        self.working.lock()
    }

    fn set(&self, phase: Phase) {
        *self.phase.lock() = phase;
    }

    fn log(&self, text: &str) {
        applog::line(text);
    }
}

fn running_version(app: &AppHandle) -> String {
    app.package_info().version.to_string()
}

fn update_dir() -> Result<PathBuf, String> {
    Ok(Known::from_os().map_err(|e| e.to_string())?.update())
}

/// A running game with one of Headstart's backends loaded.
pub struct Game {
    pub pid: u32,
    pub name: String,
}

impl Game {
    fn holds_up(self, version: String) -> Phase {
        Phase::Waiting { version, game: self.name, pid: self.pid }
    }
}

/// Why an install did not happen.
enum Stopped {
    Game(Game),
    Failed(Msg),
}

/// Installs the staged installer of `app_release`, calling `before` once nothing stands in its
/// way. The new Headstart takes this one's place, so this returns only when it did not: with why.
fn install(app: &AppHandle, copy: &Installed, dir: &Path, app_release: &AppRelease, hidden: bool, before: impl FnOnce()) -> Stopped {
    let _held_off = relays::hold_off_loads();
    match game_with_backend() {
        Ok(None) => copy.install(app, dir, &update::installer_path(dir, &app_release.version), app_release, hidden, before),
        Ok(Some(game)) => {
            applog::line(&format!("update: HeadStart {} was not installed: {} is running with a backend loaded", app_release.version, game.name));
            Stopped::Game(game)
        }
        Err(e) => Stopped::Failed(e.into()),
    }
}

fn offer(app: &AppHandle, copy: &Installed, catalog: &Catalog, running: &str) -> Result<Offer, String> {
    let testing = app.state::<App>().settings_with(|f| f.test_updates())?;
    update::offered(catalog, |named| copy.entry(named), testing, running).map_err(|e| e.to_string())
}

/// What the catalog Headstart kept offers this Headstart.
fn kept_offer(app: &AppHandle, copy: &Installed, running: &str) -> Result<Offer, String> {
    let known = Known::from_os().map_err(|e| e.to_string())?;
    match package::kept_catalog(&known.catalog(), sign::CATALOG_KEY).map_err(|e| e.to_string())? {
        Some((catalog, _)) => offer(app, copy, &catalog, running),
        None => Ok(Offer::None),
    }
}

/// For Headstart's start, after the single-instance check and before anything looks at a game:
/// notes an update that just went in, and installs one that is waiting.
fn at_start(app: &AppHandle, copy: &Installed) -> Result<(), Msg> {
    let updates = app.state::<Updates>();
    let running = running_version(app);
    let dir = update_dir()?;
    copy.tidy()?;
    if update::finish(&dir, &running).map_err(|e| e.to_string())? {
        updates.log(&format!("update: updated to HeadStart {running}"));
    }
    if !app.state::<App>().settings_with(|f| f.update_automatically())? {
        return Ok(());
    }
    let Offer::Newer(app_release) = kept_offer(app, copy, &running)? else { return Ok(()) };
    if !update::installer_path(&dir, &app_release.version).is_file() {
        return Ok(());
    }
    if let Some(failed) = update::failed(&dir).map_err(|e| e.to_string())?.filter(|f| f.version == app_release.version) {
        updates.set(Phase::InstallFailed { version: failed.version, why: failed.why.into() });
        return Ok(());
    }
    if copy.asks_password() {
        // The first look at the catalog asks, once there is a window behind the prompt.
        return Ok(());
    }
    let hidden = !startup::shows_window(&std::env::args().collect::<Vec<_>>());
    updates.set(match install(app, copy, &dir, &app_release, hidden, || {}) {
        Stopped::Game(game) => game.holds_up(app_release.version),
        Stopped::Failed(why) => Phase::InstallFailed { version: app_release.version, why },
    });
    Ok(())
}

/// Downloads the installer of `app_release` and holds it to the catalog's hash.
fn download(app: &AppHandle, dir: &Path, app_release: &AppRelease) {
    let updates = app.state::<Updates>();
    let version = app_release.version.clone();
    updates.set(Phase::Downloading { version: version.clone(), done: 0, total: app_release.installer.size });
    let staged = update::stage(&Web, dir, app_release, &mut |p| {
        updates.set(Phase::Downloading { version: version.clone(), done: p.done, total: p.total });
    });
    match staged {
        Ok(_) => {
            updates.log(&format!("update: the installer of HeadStart {version} is downloaded and checked"));
            *updates.download_again.lock() = None;
            updates.set(Phase::Ready { version });
        }
        Err(e) => {
            *updates.download_again.lock() = Some(Instant::now() + DOWNLOAD_AGAIN_AFTER);
            updates.set(Phase::DownloadFailed { version, why: e.into() });
        }
    }
}

/// What a look at the catalog finds, with a newer version on offer.
struct Facts<'a> {
    /// The version the catalog names.
    version: &'a str,
    /// Why that version's install did not take, when the update folder records that it did not.
    failed: Option<&'a str>,
    /// An installer of that version is in the update folder.
    staged: bool,
    /// Updating automatically is on.
    automatic: bool,
    /// A download that failed may be tried again now.
    retry_due: bool,
}

#[derive(Debug, PartialEq, Eq)]
enum Next {
    Keep,
    Set(Phase),
    Download,
    /// Hold the installer already there to the catalog's hash, without downloading.
    CheckStaged,
    /// See whether the game the install waited for has closed.
    LookForGame,
}

/// What to do about the newer version the catalog names, from where things stand.
fn next(now: &Phase, f: &Facts) -> Next {
    let version = f.version;
    if let Some(why) = f.failed {
        // The failure this run of Headstart saw says why in the player's language; the one kept on disk is English.
        if matches!(now, Phase::InstallFailed { version: v, .. } if v == version) {
            return Next::Keep;
        }
        return Next::Set(Phase::InstallFailed { version: version.into(), why: why.into() });
    }
    match now {
        Phase::Ready { version: v } if v == version => Next::Keep,
        Phase::Waiting { version: v, .. } if v == version => Next::LookForGame,
        Phase::DownloadFailed { version: v, .. } if v == version && !f.retry_due => Next::Keep,
        // With updating automatically off nothing is downloaded but by the player's Download.
        _ if !f.automatic && f.staged => Next::CheckStaged,
        _ if !f.automatic => Next::Set(Phase::Available { version: version.into() }),
        _ => Next::Download,
    }
}

/// Brings the phase in line with what the catalog in use offers, downloading a newer version's
/// installer when updating automatically is on.
fn step(app: &AppHandle) -> Result<(), String> {
    let updates = app.state::<Updates>();
    let Some(_working) = updates.working.try_lock() else { return Ok(()) };
    let (Some(copy), Some(catalog)) = (&updates.copy, app.state::<Packages>().catalog()) else { return Ok(()) };
    let running = running_version(app);
    let dir = update_dir()?;
    let app_release = match offer(app, copy, &catalog, &running)? {
        Offer::None => {
            if *updates.phase.lock() != Phase::UpToDate {
                update::discard(&dir).map_err(|e| e.to_string())?;
                updates.set(Phase::UpToDate);
            }
            return Ok(());
        }
        Offer::Unreadable(why) => {
            updates.set(Phase::Unreadable { why: why.into() });
            return Ok(());
        }
        Offer::Newer(app_release) => app_release,
    };
    let version = app_release.version.clone();
    if updates.named.lock().as_deref() != Some(&version) {
        updates.log(&format!("update: the catalog names HeadStart {version}, and this is {running}"));
        *updates.named.lock() = Some(version.clone());
    }
    let failed = update::failed(&dir).map_err(|e| e.to_string())?.filter(|f| f.version == version);
    let installer = update::installer_path(&dir, &version);
    let facts = Facts {
        version: &version,
        failed: failed.as_ref().map(|f| f.why.as_str()),
        staged: installer.is_file(),
        automatic: app.state::<App>().settings_with(|f| f.update_automatically())?,
        retry_due: updates.download_again.lock().is_none_or(|at| Instant::now() >= at),
    };
    let now = updates.phase.lock().clone();
    match next(&now, &facts) {
        Next::Keep => {}
        Next::Set(phase) => updates.set(phase),
        Next::Download => {
            download(app, &dir, &app_release);
            if copy.asks_password() && *updates.phase.lock() == (Phase::Ready { version: version.clone() }) {
                // A password prompt comes up only as the player opens Headstart, never over
                // what they are doing or as they log in.
                if now == Phase::Unchecked && facts.staged && startup::shows_window(&std::env::args().collect::<Vec<_>>()) {
                    install_now(app, copy, &dir, &app_release);
                } else {
                    tray::tell_update_ready(&version)?;
                }
            }
        }
        Next::CheckStaged => check_staged(&updates, &installer, &app_release)?,
        Next::LookForGame => {
            // By its process first: a game that is closing loses its window, which is how
            // Windows games are found, before it lets go of the backend.
            if matches!(now, Phase::Waiting { pid, .. } if matches!(process::backend_module(pid), Ok(Some(_)))) {
                return Ok(());
            }
            updates.set(match game_with_backend()? {
                Some(game) => game.holds_up(version),
                None => Phase::Ready { version },
            });
        }
    }
    Ok(())
}

/// Sets the phase from the staged installer: Ready when it is the one the catalog names, else
/// Available, so Download fetches it again.
fn check_staged(updates: &Updates, installer: &Path, app_release: &AppRelease) -> Result<(), String> {
    let version = app_release.version.clone();
    let stamp = stamp(installer, &app_release.installer.sha256);
    if stamp.is_some() && *updates.mismatched.lock() == stamp {
        updates.set(Phase::Available { version });
        return Ok(());
    }
    match update::verify(installer, app_release) {
        Ok(()) => {
            *updates.mismatched.lock() = None;
            updates.set(Phase::Ready { version });
        }
        Err(e) => {
            // Not the installer the catalog names: Download fetches it again. One that
            // cannot be read is a problem of its own, said beside the phase, and is
            // read again at the next look.
            let unread = !matches!(e, headstart_core::Error::Invalid(_));
            *updates.mismatched.lock() = if unread { None } else { stamp };
            updates.set(Phase::Available { version });
            if unread {
                return Err(e.to_string());
            }
        }
    }
    Ok(())
}

/// Opens Headstart's log and, in a copy that updates itself, runs an install that is waiting.
/// Called as Headstart starts, before anything looks at a game. Nothing here stops Headstart
/// starting: what goes wrong is shown on the Settings page.
pub fn start(app: &AppHandle) {
    applog::open();
    let (copy, start_problem) = match Installed::find() {
        Ok(copy) => (copy, None),
        Err(e) => (None, Some(msg!("update.error.installed_unknown").because(e))),
    };
    app.manage(Updates::new(copy, start_problem));
    let updates = app.state::<Updates>();
    if let Some(copy) = &updates.copy {
        if let Err(e) = at_start(app, copy) {
            updates.log(&format!("update: {e}"));
            *updates.start_problem.lock() = Some(e);
        }
    }
}

/// How long after one look at the catalog the next is due, from where things stand now.
fn look_every(now: &Phase) -> Duration {
    match now {
        Phase::Unchecked => LOOK_FOR_CATALOG_EVERY,
        Phase::Waiting { .. } => LOOK_FOR_GAME_EVERY,
        _ => LOOK_EVERY,
    }
}

/// Waits until the next look is due. Where things stand is read again each second: the player's
/// Restart to update can find a game in its way part way through the wait.
fn wait_for_next_look(phase: &Mutex<Phase>) {
    let looked = Instant::now();
    while looked.elapsed() < look_every(&phase.lock()) {
        std::thread::sleep(Duration::from_secs(1));
    }
}

/// Keeps the phase in line with the catalog from a thread of its own, in a copy that updates
/// itself. Called once the catalog's own state is there.
pub fn watch(app: &AppHandle) -> Result<(), String> {
    if app.state::<Updates>().copy.is_none() {
        return Ok(());
    }
    let handle = app.clone();
    std::thread::Builder::new()
        .name("app-update".into())
        .spawn(move || loop {
            *handle.state::<Updates>().step_problem.lock() = step(&handle).err().map(Msg::from);
            wait_for_next_look(&handle.state::<Updates>().phase);
        })
        .map_err(|e| format!("starting the update thread: {e}"))?;
    Ok(())
}

#[tauri::command]
pub fn update_state(app: AppHandle) -> UpdateView {
    let updates = app.state::<Updates>();
    let phase = updates.phase.lock().clone();
    let mut problems = [updates.start_problem.lock().clone(), updates.step_problem.lock().clone(), applog::problem().map(Msg::from)].into_iter().flatten();
    let problem = problems.next().map(|first| {
        let more: Vec<String> = first.detail.clone().into_iter().chain(problems.map(|p| p.to_string())).collect();
        if more.is_empty() { first } else { first.because(more.join("; ")) }
    });
    UpdateView { running: running_version(&app), phase, content: crate::content::phase(&app), asks_password: updates.copy.as_ref().is_some_and(Installed::asks_password), problem }
}

/// Fetches the catalog and looks at it now, rather than at the next six hours' fetch: the hidden
/// Check now button, for testing updates.
#[tauri::command]
pub async fn check_for_update(app: AppHandle) -> Result<UpdateView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        crate::packages::fetch_catalog(&app)?;
        step(&app)?;
        Ok(update_state(app))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The release the phase names, read again from the catalog in use.
fn offered(app: &AppHandle, version: &str) -> Result<AppRelease, String> {
    let catalog = app.state::<Packages>().catalog().ok_or("HeadStart has no catalog yet")?;
    let updates = app.state::<Updates>();
    let copy = updates.copy.as_ref().ok_or("this copy of HeadStart does not update itself")?;
    match offer(app, copy, &catalog, &running_version(app))? {
        Offer::Newer(app_release) if app_release.version == version => Ok(app_release),
        _ => Err(format!("the catalog no longer names HeadStart {version}")),
    }
}

/// Downloads the version on offer now: the player's Download with updating automatically off,
/// and Try again after a download or an install that failed.
#[tauri::command]
pub async fn download_update(app: AppHandle) -> Result<UpdateView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let updates = app.state::<Updates>();
        {
            let _working = updates.working.lock();
            let version = match updates.phase.lock().clone() {
                Phase::Available { version } | Phase::DownloadFailed { version, .. } | Phase::InstallFailed { version, .. } => version,
                _ => return Err("there is no update to download".to_string()),
            };
            let app_release = offered(&app, &version)?;
            let dir = update_dir()?;
            update::clear_failed(&dir).map_err(|e| e.to_string())?;
            download(&app, &dir, &app_release);
        }
        Ok(update_state(app))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Saves where the window is, which Headstart's exit does, and an installer ends it without one.
/// On the main thread: the plugin asks the window while it holds a lock the main thread takes as
/// the window moves. Waited on only so long, since the update goes in either way.
fn keep_window_place(app: &AppHandle) {
    let (tx, rx) = std::sync::mpsc::channel();
    let main = app.clone();
    let asked = app.run_on_main_thread(move || {
        let _ = tx.send(main.save_window_state(StateFlags::all() & !StateFlags::VISIBLE).map_err(|e| e.to_string()));
    });
    let saved = match asked {
        Ok(()) => rx.recv_timeout(Duration::from_secs(2)).unwrap_or_else(|e| Err(e.to_string())),
        Err(e) => Err(e.to_string()),
    };
    if let Err(e) = saved {
        applog::line(&format!("update: the window's place was not saved: {e}"));
    }
}

/// Installs the update with Headstart up. It ends this Headstart, so first what its exit does is
/// done here: the webcam is given back as it was found, mouse look stops and the window's place is saved. Returns only when
/// the update did not go in, with the phase saying why.
fn install_now(app: &AppHandle, copy: &Installed, dir: &Path, app_release: &AppRelease) {
    let updates = app.state::<Updates>();
    let version = app_release.version.clone();
    let mut stopped_for_it = StoppedForExit::default();
    let stopped = install(app, copy, dir, app_release, false, || {
        updates.set(Phase::Installing { version: version.clone() });
        stopped_for_it = app.state::<App>().stop_before_exit();
        crate::plugin_games::clear(app);
        keep_window_place(app);
    });
    crate::headset::go_on(&app.state::<App>());
    updates.set(match stopped {
        Stopped::Game(game) => game.holds_up(version),
        Stopped::Failed(why) => {
            let why = match stopped_for_it {
                StoppedForExit { webcam: false, mouse_look: false } => why,
                StoppedForExit { webcam: true, mouse_look: false } => msg!("update.error.stopped_webcam", why = why),
                StoppedForExit { webcam: false, mouse_look: true } => msg!("update.error.stopped_mouse_look", why = why),
                StoppedForExit { webcam: true, mouse_look: true } => msg!("update.error.stopped_both", why = why),
            };
            Phase::InstallFailed { version, why }
        }
    });
}

/// The player's Restart to update. Returns only when the update did not go in.
#[tauri::command]
pub async fn install_update(app: AppHandle) -> Result<UpdateView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let updates = app.state::<Updates>();
        {
            let _working = updates.working.lock();
            let version = match updates.phase.lock().clone() {
                Phase::Ready { version } | Phase::Waiting { version, .. } => version,
                _ => return Err("there is no update ready to install".to_string()),
            };
            let copy = updates.copy.as_ref().ok_or("this copy of HeadStart does not update itself")?;
            install_now(&app, copy, &update_dir()?, &offered(&app, &version)?);
        }
        Ok(update_state(app))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_staged_installer_keeps_its_stamp_until_its_file_or_the_hash_it_is_held_to_changes() {
        let dir = std::env::temp_dir().join(format!("headstart-update-stamp-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("installer.exe");
        std::fs::write(&file, b"one").unwrap();
        let first = stamp(&file, "aa").unwrap();
        assert_eq!(stamp(&file, "aa"), Some(first.clone()));
        assert_ne!(stamp(&file, "bb"), Some(first.clone()));
        std::fs::write(&file, b"longer").unwrap();
        assert_ne!(stamp(&file, "aa"), Some(first));
        assert_eq!(stamp(&dir.join("missing.exe"), "aa"), None);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    const FACTS: Facts = Facts { version: "0.2.0", failed: None, staged: false, automatic: true, retry_due: true };

    fn phase_named(version: &str) -> Vec<Phase> {
        let v = || version.to_string();
        vec![
            Phase::Unchecked,
            Phase::UpToDate,
            Phase::Unreadable { why: "x".into() },
            Phase::Available { version: v() },
            Phase::Ready { version: v() },
            Phase::Waiting { version: v(), game: "g".into(), pid: 7 },
            Phase::DownloadFailed { version: v(), why: "x".into() },
            Phase::InstallFailed { version: v(), why: "x".into() },
        ]
    }

    #[test]
    fn a_newer_version_is_downloaded_once_when_updating_automatically_is_on() {
        for now in [Phase::Unchecked, Phase::UpToDate, Phase::Unreadable { why: "x".into() }, Phase::Available { version: "0.2.0".into() }] {
            assert_eq!(next(&now, &FACTS), Next::Download, "{now:?}");
        }
        assert_eq!(next(&Phase::Ready { version: "0.2.0".into() }, &Facts { staged: true, ..FACTS }), Next::Keep);
        assert_eq!(next(&Phase::Waiting { version: "0.2.0".into(), game: "g".into(), pid: 7 }, &Facts { staged: true, ..FACTS }), Next::LookForGame);
    }

    #[test]
    fn a_game_in_the_way_of_an_update_is_looked_for_every_two_seconds() {
        assert_eq!(look_every(&Phase::Waiting { version: "0.2.0".into(), game: "g".into(), pid: 7 }), Duration::from_secs(2));
        assert_eq!(look_every(&Phase::Unchecked), LOOK_FOR_CATALOG_EVERY);
        assert_eq!(look_every(&Phase::Ready { version: "0.2.0".into() }), LOOK_EVERY);
    }

    #[test]
    fn a_game_found_in_the_way_part_way_through_a_wait_cuts_it_short() {
        let phase = Mutex::new(Phase::Ready { version: "0.2.0".into() });
        let started = Instant::now();
        std::thread::scope(|s| {
            s.spawn(|| wait_for_next_look(&phase));
            std::thread::sleep(Duration::from_millis(200));
            *phase.lock() = Phase::Waiting { version: "0.2.0".into(), game: "g".into(), pid: 7 };
        });
        assert!(started.elapsed() < LOOK_EVERY / 2, "{:?}", started.elapsed());
    }

    #[test]
    fn a_version_the_catalog_moved_past_is_left_for_the_one_it_names_now() {
        for now in phase_named("0.1.5") {
            assert_eq!(next(&now, &FACTS), Next::Download, "{now:?}");
        }
    }

    #[test]
    fn a_failed_download_waits_before_it_is_tried_again() {
        let failed = Phase::DownloadFailed { version: "0.2.0".into(), why: "no network".into() };
        assert_eq!(next(&failed, &Facts { retry_due: false, ..FACTS }), Next::Keep);
        assert_eq!(next(&failed, &FACTS), Next::Download);
    }

    #[test]
    fn an_install_that_did_not_take_is_never_started_again_by_a_look_at_the_catalog() {
        let facts = Facts { failed: Some("exit code 2"), staged: true, ..FACTS };
        for now in phase_named("0.2.0") {
            if matches!(now, Phase::InstallFailed { .. }) {
                assert_eq!(next(&now, &facts), Next::Keep, "it says why already");
                continue;
            }
            assert_eq!(next(&now, &facts), Next::Set(Phase::InstallFailed { version: "0.2.0".into(), why: "exit code 2".into() }), "{now:?}");
        }
    }

    #[test]
    fn with_updating_automatically_off_nothing_is_downloaded() {
        let off = Facts { automatic: false, ..FACTS };
        for now in phase_named("0.2.0").into_iter().chain(phase_named("0.1.5")) {
            let got = next(&now, &off);
            assert_ne!(got, Next::Download, "{now:?}");
            assert_ne!(next(&now, &Facts { staged: true, ..off }), Next::Download, "{now:?}");
        }
        assert_eq!(next(&Phase::UpToDate, &off), Next::Set(Phase::Available { version: "0.2.0".into() }));
        assert_eq!(next(&Phase::UpToDate, &Facts { staged: true, ..off }), Next::CheckStaged);
        assert_eq!(next(&Phase::Ready { version: "0.2.0".into() }, &Facts { staged: true, ..off }), Next::Keep);
    }
}
