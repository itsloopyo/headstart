// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's catalog of packages (docs/packages.md) and the packages it downloads. The
//! catalog kept on disk is read at startup and a new one fetched then, every six hours, and
//! each time Play starts a game that has a package or one is turned on another way, at most
//! once in `FETCH_FOR_A_GAME_EVERY`. Before its game starts or is turned on, a package is
//! downloaded when this PC has no version of it or an older one than the catalog names, and a
//! newer version of one already here is downloaded as soon as a catalog names it. A development build also
//! keeps each package's dev build, beside the released one and never in its place.
//!
//! A player can have a game's package take its pre-releases (`follow_prereleases`), in any build
//! of Headstart. The dev release is then the one the package's released line follows for as long
//! as it is the later build (`Entry::prerelease`), and the stable release is again once it is out.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Weak};
use std::time::{Duration, Instant};

use headstart_core::catalog::{CatalogBackend, CatalogGame};
use headstart_core::game_files::{Known, Place};
use headstart_core::locale::Msg;
use headstart_core::msg;
use headstart_core::package::settings::{self, RowEdit, Schema, SettingsView};
use headstart_core::package::store::{Installed, Line, Progress, Store, Web};
use headstart_core::package::{self, sign, Catalog, Entry, Release};
use headstart_core::process;
use headstart_core::stores::StoreIds;
use parking_lot::{Condvar, Mutex};
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};

use crate::settings::{Edit, Key, Setting};
use crate::App;

const REFRESH_EVERY: Duration = Duration::from_secs(6 * 60 * 60);

/// How long a fetch of the catalog, whatever started it, stands for a game turned on outside
/// Play: the fetch runs on Auto head tracking's thread, which also drives the webcam, the tray and
/// window placement, and a game Play has just started was fetched for already.
const FETCH_FOR_A_GAME_EVERY: Duration = Duration::from_secs(5 * 60);

/// Whether a game turned on outside Play fetches the catalog first, with the last fetch begun
/// at `last` (none yet: `None`).
fn fetch_due(last: Option<Instant>, now: Instant) -> bool {
    last.is_none_or(|last| now.saturating_duration_since(last) >= FETCH_FOR_A_GAME_EVERY)
}

/// The release of `entry` that `line` holds: its stable release, or its dev release. With
/// `early`, the player's yes to the package's pre-releases, the released line holds the dev
/// release while it is the later build. A package with no dev release has no dev build, and its
/// stable release never stands in for one.
fn release_on(entry: &Entry, line: Line, early: bool) -> Option<&Release> {
    match line {
        Line::Released => entry.prerelease().filter(|_| early).or(entry.channels.stable.as_ref()),
        Line::Development => entry.channels.dev.as_ref(),
    }
}

/// The key of `entry`'s game in the catalog of games, which the settings name it by.
fn game_key(entry: &Entry) -> String {
    format!("{}/{}", entry.kind.backend(), entry.game.name)
}

/// Whether the player has `entry`'s package take its pre-releases too.
fn early(app: &AppHandle, entry: &Entry) -> Result<bool, String> {
    let key = game_key(entry);
    app.state::<App>().settings_with(|f| f.prerelease_game(&key))
}

/// The catalog's name for the channel that holds `line`.
fn channel(line: Line) -> &'static str {
    match line {
        Line::Released => "stable",
        Line::Development => "dev",
    }
}

/// The line a command's `dev` flag picks: the dev build, or the released package.
fn line_of(dev: bool) -> Line {
    if dev {
        Line::Development
    } else {
        Line::Released
    }
}

/// The releases of `entry` this build of Headstart lists, downloads and updates, each with the
/// line that holds it: the stable release, and in a build that shows pre-release games
/// (`prerelease_shown`, `crate::PRERELEASE_SHOWN`) the dev release beside it.
fn followed(entry: &Entry, prerelease_shown: bool, early: bool) -> Vec<(Line, &Release)> {
    let lines: &[Line] = if prerelease_shown { &[Line::Released, Line::Development] } else { &[Line::Released] };
    lines.iter().filter_map(|&line| release_on(entry, line, early).map(|r| (line, r))).collect()
}

enum Download {
    Running(Progress),
    /// Why it failed, and the version it was of, where it got as far as having one.
    Failed(Msg, Option<String>),
}

/// Whether `download` failed for the version `named`, or for a reason that is no version's own.
/// A failure says nothing about a version the catalog named after it.
fn failed_for(download: Option<&Download>, named: Option<&str>) -> bool {
    matches!(download, Some(Download::Failed(_, of)) if of.is_none() || of.as_deref() == named)
}

/// Whether the version `named` is downloaded because the one before it failed to: `here` is then
/// still the version from before both.
fn follows_a_failure(download: Option<&Download>, here: &str, named: Option<&str>) -> bool {
    matches!((download, named), (Some(Download::Failed(_, Some(of))), Some(named)) if of != named && here != named)
}

/// A running game whose package is downloading, turned on once it is in.
#[derive(Clone, Copy)]
struct Waiting {
    /// When the process started, so a later process given the same id is not taken for it.
    started: u64,
    /// Turned on by hand (try untested, accepted warning), or by Auto head tracking when `None`.
    by_hand: Option<(bool, bool)>,
    /// Which of the package's two downloads it waits for.
    line: Line,
}

#[derive(Default)]
pub struct Packages {
    catalog: Mutex<Option<Arc<Catalog>>>,
    /// Why the kept catalog could not be read, or the last fetch failed, until one works; or
    /// that the kept one was replaced without the sequence check, until the next fetch.
    catalog_error: Mutex<Option<Msg>>,
    /// What went wrong tidying the store after the last download, or looking for updates.
    store_error: Mutex<Option<Msg>>,
    /// Downloads running or failed, by package id and line.
    downloads: Mutex<BTreeMap<(String, Line), Download>>,
    /// Told each time a download ends, in or failed, for Play's wait on `downloads`.
    download_ended: Condvar,
    waiting: Mutex<BTreeMap<u32, Waiting>>,
    /// The games Play started from a dev build's tile, by process id, with when each process
    /// started so a later process given the same id is not taken for it. They load their
    /// package's dev build; every other game loads the released one.
    dev_started: Mutex<BTreeMap<u32, u64>>,
    /// The store while something uses it. A second open in this process would wait on the
    /// first's lock, so every user shares one; it closes when the last lets go, and then the
    /// command line can open it. Headstart never waits for the command line to let go: the
    /// thread that would wait is often Auto head tracking's.
    store: Mutex<Weak<Store>>,
    /// Held through each download: two at once could write the same blob.
    one_download: Mutex<()>,
    /// Held through each fetch of the catalog, so the six-hourly one and Play's never both
    /// update from the same catalog before it.
    one_refresh: Mutex<()>,
    /// When the last fetch of the catalog began, for `fetch_due`.
    last_fetch: Mutex<Option<Instant>>,
}

impl Packages {
    pub fn catalog(&self) -> Option<Arc<Catalog>> {
        self.catalog.lock().clone()
    }

    fn store(&self) -> Result<Arc<Store>, Msg> {
        let mut held = self.store.lock();
        if let Some(store) = held.upgrade() {
            return Ok(store);
        }
        let root = Known::from_os().map_err(|e| e.to_string())?.packages();
        let in_use = format!("another HeadStart or headstart-cli is using {}; try again once it is done", root.display());
        let store = Arc::new(Store::open(root, &mut || Err(headstart_core::Error::Invalid(in_use.clone()))).map_err(|e| e.to_string())?);
        *held = Arc::downgrade(&store);
        Ok(store)
    }
}

/// Reads the kept catalog, then fetches a new one now and every six hours, each time
/// downloading the newer version of any package already here.
pub fn start(app: &AppHandle) -> std::io::Result<()> {
    app.manage(Packages::default());
    let handle = app.clone();
    std::thread::Builder::new().name("package-catalog".into()).spawn(move || {
        let packages = handle.state::<Packages>();
        let dir = match Known::from_os() {
            Ok(known) => known.catalog(),
            Err(e) => {
                *packages.catalog_error.lock() = Some(e.into());
                return;
            }
        };
        match package::kept_catalog(&dir, sign::CATALOG_KEY) {
            Ok(kept) => *packages.catalog.lock() = kept.map(|(c, _)| Arc::new(c)),
            Err(e) => *packages.catalog_error.lock() = Some(e.into()),
        }
        loop {
            // The Games page says what went wrong.
            let _ = refresh(&handle, &dir);
            std::thread::sleep(REFRESH_EVERY);
        }
    })?;
    Ok(())
}

/// Fetches the catalog now, with why it could not.
pub fn fetch_catalog(app: &AppHandle) -> Result<(), String> {
    refresh(app, &Known::from_os().map_err(|e| e.to_string())?.catalog()).map_err(|e| e.to_string())
}

/// Fetches the catalog into `dir` and starts the download of the newer version of any package
/// already here (`update_downloaded`). A fetch that fails leaves the catalog Headstart has in
/// use, and the Games page says why.
fn refresh(app: &AppHandle, dir: &Path) -> Result<(), Msg> {
    let packages = app.state::<Packages>();
    let _one = packages.one_refresh.lock();
    *packages.last_fetch.lock() = Some(Instant::now());
    let before = packages.catalog();
    match package::update_catalog(dir) {
        Ok(taken) => {
            if before.as_ref().map(|b| b.sequence) != Some(taken.catalog.sequence) {
                crate::applog::line(&format!("catalog: took sequence {}", taken.catalog.sequence));
            }
            *packages.catalog_error.lock() = taken.replaced.map(Msg::from);
            if let Some(before) = before {
                update_downloaded(app, &before, &taken.catalog);
            }
            *packages.catalog.lock() = Some(Arc::new(taken.catalog));
            Ok(())
        }
        Err(e) => {
            let why = msg!("package.error.catalog").because(e);
            *packages.catalog_error.lock() = Some(why.clone());
            Err(why)
        }
    }
}

/// Downloads the version `now` names of each release this build follows (`followed`) whose
/// current version here, on its line, is the one `before` named. A version the player chose (a
/// rollback, the dev channel from the command line) is not the one the catalog named, and
/// stays.
fn update_downloaded(app: &AppHandle, before: &Catalog, now: &Catalog) {
    let packages = app.state::<Packages>();
    let store = match packages.store() {
        Ok(s) => s,
        Err(e) => {
            *packages.store_error.lock() = Some(msg!("package.error.look").because(e));
            return;
        }
    };
    for entry in &now.packages {
        let early = match early(app, entry) {
            Ok(early) => early,
            // Headstart's window says what is wrong with settings.toml.
            Err(e) => {
                crate::applog::line(&format!("packages: no updates were looked for, as the settings could not be read: {e}"));
                return;
            }
        };
        for (line, release) in followed(entry, crate::PRERELEASE_SHOWN, early) {
            match store.current(entry, line) {
                Ok(Some(here)) => {
                    let here = &here.manifest.version;
                    let after_failure = follows_a_failure(packages.downloads.lock().get(&(entry.id.clone(), line)), here, Some(&release.version));
                    if after_failure || updates(before.get(&entry.id), entry, here, line, early) {
                        download(app, entry, line);
                    }
                }
                Ok(None) => {}
                // A current version that cannot be read may be downloading again right now.
                Err(e) => {
                    let mut downloads = packages.downloads.lock();
                    let key = (entry.id.clone(), line);
                    if !matches!(downloads.get(&key), Some(Download::Running(_))) {
                        downloads.insert(key, Download::Failed(e.into(), None));
                    }
                }
            }
        }
    }
}

/// Whether the package at `here` on `line` is updated to the version `now` names for that
/// line: `here` is the version the catalog before (`before`) named for it, and `now` names
/// another.
fn updates(before: Option<&Entry>, now: &Entry, here: &str, line: Line, early: bool) -> bool {
    let named = |e: &Entry| release_on(e, line, early).map(|r| r.version.clone());
    let Some(was) = before.and_then(named) else { return false };
    was == here && named(now).is_some_and(|v| v != was)
}

/// Starts downloading the release of `entry` that `line` holds, unless it is downloading
/// already. Once it is in, it becomes the version loaded next on that line, and the games
/// waiting for it are turned on.
fn download(app: &AppHandle, entry: &Entry, line: Line) {
    let packages = app.state::<Packages>();
    let key = (entry.id.clone(), line);
    let release = {
        // The release is picked under the lock `follow_prereleases` changes the choice under, so a
        // download is never of what the player has just turned away from.
        let mut downloads = packages.downloads.lock();
        if matches!(downloads.get(&key), Some(Download::Running(_))) {
            return;
        }
        let release = match early(app, entry) {
            Ok(early) => release_on(entry, line, early).cloned(),
            Err(e) => {
                downloads.insert(key, Download::Failed(e.into(), None));
                return;
            }
        };
        let Some(release) = release else {
            downloads.insert(key, Download::Failed(msg!("package.error.not_listed", name = &entry.name).because(format!("no {} release", channel(line))), None));
            return;
        };
        downloads.insert(key.clone(), Download::Running(Progress { done: 0, total: 0 }));
        release
    };
    let listed = entry;
    let version = release.version.clone();
    let name = entry.name.clone();
    let (handle, entry, running) = (app.clone(), entry.clone(), key.clone());
    let spawned = std::thread::Builder::new().name(format!("package-{}", entry.id)).spawn(move || {
        let packages = handle.state::<Packages>();
        // Play waits for this download to end, so a panic in it has to end it too.
        let mut ended = Ended { packages: &packages, key: running.clone(), version: release.version.clone(), settled: false };
        let got = {
            let _one = packages.one_download.lock();
            packages.store().and_then(|store| {
                store
                    .install(&Web, &entry, &release, &mut |progress| {
                        packages.downloads.lock().insert(running.clone(), Download::Running(progress));
                    })
                    .and_then(|_| store.make_current(&entry.id, &release.version, line))
                    .map_err(|e| e.to_string())?;
                // The new version is in either way. What a running game holds open is left for
                // the next prune, as the store means it to be.
                *packages.store_error.lock() = store.prune().err().map(|e| msg!("package.error.old").because(e));
                Ok::<(), Msg>(())
            })
        };
        // What runs after the outcome is written can take long enough for another download of
        // the same key to start, and its Running is not this one's to mark failed.
        match got {
            Ok(()) => {
                crate::applog::line(&match line {
                    Line::Released => format!("package {}: {} is now current", entry.id, release.version),
                    Line::Development => format!("package {}: {} is now current for its dev build's tile", entry.id, release.version),
                });
                packages.downloads.lock().remove(&running);
                ended.settled = true;
                packages.download_ended.notify_all();
                downloaded(&handle, &entry, line);
            }
            Err(e) => {
                let why = msg!("package.error.download_version", name = &entry.name, version = &release.version).because(e);
                packages.downloads.lock().insert(running, Download::Failed(why.clone(), Some(release.version.clone())));
                ended.settled = true;
                packages.download_ended.notify_all();
                failed(&handle, &entry, line, &why);
            }
        }
    });
    if let Err(e) = spawned {
        let why = msg!("package.error.download", name = name).because(e);
        packages.downloads.lock().insert(key, Download::Failed(why.clone(), Some(version)));
        packages.download_ended.notify_all();
        failed(app, listed, line, &why);
    }
}

/// Marks a download that stopped without saying how as failed, and wakes who waits for it.
/// Once `settled`, the download says how it ended itself.
struct Ended<'a> {
    packages: &'a Packages,
    key: (String, Line),
    version: String,
    settled: bool,
}

impl Drop for Ended<'_> {
    fn drop(&mut self) {
        if self.settled {
            return;
        }
        let mut downloads = self.packages.downloads.lock();
        if matches!(downloads.get(&self.key), Some(Download::Running(_))) {
            downloads.insert(self.key.clone(), Download::Failed(msg!("package.error.fault"), Some(self.version.clone())));
        }
        self.packages.download_ended.notify_all();
    }
}

/// Whether Play downloads the version the catalog names (`named`) before it starts the game:
/// when no version here can be loaded (`current` is None), and when the one here is another
/// and the named one was never downloaded. A named version that is on this PC and not current
/// (`named_on_disk`) is one the player went back from, and Play leaves their choice alone
/// until the catalog names a version they have not had.
fn play_downloads(current: Option<&str>, named: &str, named_on_disk: bool) -> bool {
    current.is_none_or(|here| here != named && !named_on_disk)
}

/// Brings in the package Play is about to start a game with, and returns once it is here:
/// the released package `id`, or with `dev` its dev build. The catalog is fetched first, the
/// version it names is downloaded when `play_downloads` says so, and Play waits for that
/// download, or for one the fetch started. A PC that is offline starts the game with the
/// version it has.
pub fn bring_in(app: &AppHandle, id: &str, dev: bool) -> Result<(), Msg> {
    let packages = app.state::<Packages>();
    let line = line_of(dev);
    let _ = refresh(app, &Known::from_os().map_err(|e| e.to_string())?.catalog());
    let catalog = packages.catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
    let entry = catalog.get(id).ok_or_else(|| msg!("package.error.not_listed", name = id))?;
    let store = packages.store()?;
    let key = (id.to_string(), line);
    // A current version that cannot be read is put right by downloading it again.
    let current = store.current(entry, line).ok().flatten().map(|i| i.manifest.version);
    let mut waited = match release_on(entry, line, early(app, entry)?) {
        Some(named) => {
            let on_disk = package::version_dir(store.root(), id, &named.version).join(package::MANIFEST_FILE).is_file();
            play_downloads(current.as_deref(), &named.version, on_disk)
        }
        // The catalog took the release down: the version here still loads, and with none the download says so.
        None => current.is_none(),
    };
    if waited {
        download(app, entry, line);
    }
    // Only a download this Play waited for says anything about this start.
    let failed = {
        let mut downloads = packages.downloads.lock();
        while matches!(downloads.get(&key), Some(Download::Running(_))) {
            waited = true;
            packages.download_ended.wait(&mut downloads);
        }
        match downloads.get(&key) {
            Some(Download::Failed(why, _)) if waited => Some(why.clone()),
            _ => None,
        }
    };
    let here = match (store.current(entry, line), &failed) {
        (Ok(here), _) => here.map(|i| i.manifest.version),
        (Err(_), Some(why)) => return Err(msg!("package.error.not_started", name = &entry.name, why = why.clone())),
        (Err(e), None) => return Err(e.into()),
    };
    if let Some(kept) = starts_with(entry, here.as_deref(), failed.as_ref())? {
        crate::applog::line(&kept);
    }
    Ok(())
}

/// Whether Play starts `entry`'s game once its package's download has ended, with `here` the
/// version current then and `failed` why the download failed when it did. A newer version
/// that did not download leaves the one here to start with, and the line to log says so; with
/// none here the game is not started, since Play would start it without head tracking.
fn starts_with(entry: &Entry, here: Option<&str>, failed: Option<&Msg>) -> Result<Option<String>, Msg> {
    match (here, failed) {
        (Some(_), None) => Ok(None),
        (Some(version), Some(why)) => Ok(Some(format!("Play starts {} with {} {version}, the version here: {why}", entry.game.name, entry.name))),
        (None, Some(why)) => Err(msg!("package.error.not_started", name = &entry.name, why = why.clone())),
        // A download that ends without failing has made its version current, so it went since.
        (None, None) => Err(msg!("package.error.deleted", name = &entry.name)),
    }
}

/// The games running `entry`'s game that wait for its download on `line`, taken off the wait.
/// Waiters whose process has ended are dropped.
fn take_waiting(app: &AppHandle, entry: &Entry, line: Line) -> Vec<(u32, Waiting)> {
    let packages = app.state::<Packages>();
    let mut waiting = packages.waiting.lock();
    waiting.retain(|&pid, w| process::started(pid).is_ok_and(|s| s == w.started));
    let ours: Vec<_> = waiting.iter().filter(|(&pid, w)| w.line == line && is_game(pid, entry)).map(|(&p, &w)| (p, w)).collect();
    waiting.retain(|pid, _| !ours.iter().any(|(p, _)| p == pid));
    ours
}

fn is_game(pid: u32, entry: &Entry) -> bool {
    process::exe_path(pid).is_ok_and(|exe| exe.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case(&entry.game.exe)))
}

/// Puts `note` on the page of the game in `pid` while it still waits for its package. Checked
/// under the notes' lock, and `downloaded` takes the game off the wait before it takes that
/// lock, so a note written here never lands after the game was turned on.
fn note_while_waiting(app: &AppHandle, pid: u32, note: Msg) {
    let state = app.state::<App>();
    let mut done = state.auto_done.lock();
    if app.state::<Packages>().waiting.lock().contains_key(&pid) {
        done.insert(pid, Some(note));
    }
}

/// Tells the games waiting for `entry`'s download on `line` why it did not come in. Where a
/// version of the package is here, they are turned on with it (`ready_for`), as Play starts a
/// game with it. With none, they stay waiting: a download asked for again from the game's tile
/// that comes in turns them on.
fn failed(app: &AppHandle, entry: &Entry, line: Line, why: &Msg) {
    let packages = app.state::<Packages>();
    let note = msg!("package.error.this_game", why = why.clone());
    let waiting: Vec<(u32, Waiting)> = packages.waiting.lock().iter().filter(|(_, w)| w.line == line).map(|(&pid, &w)| (pid, w)).collect();
    // A store that cannot be read leaves the games waiting, with why the download failed.
    let here = packages.store().is_ok_and(|store| matches!(store.current(entry, line), Ok(Some(_))));
    for (pid, w) in waiting.into_iter().filter(|&(pid, _)| is_game(pid, entry)) {
        note_while_waiting(app, pid, note.clone());
        if !here {
            continue;
        }
        match w.by_hand {
            None => {
                app.state::<App>().auto_done.lock().remove(&pid);
            }
            Some((try_untested, accepted_warning)) => {
                // On, it keeps the note: the player is told the version they asked for did not come.
                let note = match crate::enable::enable_by_hand(app, pid, try_untested, accepted_warning) {
                    Ok(_) => note.clone(),
                    Err(e) => e,
                };
                app.state::<App>().auto_done.lock().insert(pid, Some(note));
            }
        }
    }
}

/// Turns on the games that waited for `entry`'s download on `line`: those turned on by hand
/// here with the same choices, and those Auto head tracking waited for by letting it look at them again.
fn downloaded(app: &AppHandle, entry: &Entry, line: Line) {
    let state = app.state::<App>();
    for (pid, w) in take_waiting(app, entry, line) {
        let Some((try_untested, accepted_warning)) = w.by_hand else {
            state.auto_done.lock().remove(&pid);
            continue;
        };
        let note = match crate::enable::enable_by_hand(app, pid, try_untested, accepted_warning) {
            Ok(_) => msg!("enable.on_downloaded", name = &entry.name),
            Err(e) => e.within(msg!("enable.not_on_downloaded_unsaid", name = &entry.name), |why| {
                msg!("enable.not_on_downloaded", name = &entry.name, why = why)
            }),
        };
        state.auto_done.lock().insert(pid, Some(note));
    }
}

/// Remembers that Play started the game in `pid` from its package's dev build tile, so every
/// load into that process takes the dev build, the one after a download included.
pub fn started_from_dev_tile(app: &AppHandle, pid: u32) -> Result<(), String> {
    let started = process::started(pid).map_err(|e| e.to_string())?;
    let packages = app.state::<Packages>();
    let mut dev_started = packages.dev_started.lock();
    dev_started.retain(|&p, s| process::started(p).is_ok_and(|now| now == *s));
    dev_started.insert(pid, started);
    Ok(())
}

/// Forgets that the game in `pid` was started from a dev build's tile.
pub fn not_from_dev_tile(app: &AppHandle, pid: u32) {
    app.state::<Packages>().dev_started.lock().remove(&pid);
}

/// Which of its package's lines the process `pid`, started at `started`, loads: the dev build
/// only for a process Play started from a dev build's tile (`dev_started`) in a build that
/// shows pre-release games, and the released package for every other, however it was started
/// or turned on.
fn line_for(dev_started: &BTreeMap<u32, u64>, pid: u32, started: u64, prerelease_shown: bool) -> Line {
    if prerelease_shown && dev_started.get(&pid) == Some(&started) {
        Line::Development
    } else {
        Line::Released
    }
}

/// What turning on the game in `pid` needs from the catalog.
pub enum Ready {
    /// The catalog has no package for it: its backend runs from its profiles.
    NoPackage,
    Package(Installed),
    /// Its package, or the newer version of it the catalog names, is not here yet, and now
    /// downloads; the message, already on the game's page, says so.
    Downloading(Msg),
}

/// Whether a game turned on outside Play loads the version here (`here`) rather than wait for
/// the one the catalog names (`named`, with whether it is on this PC): as Play would start it
/// (`play_downloads`), and whatever the catalog names once its download has failed
/// (`download_failed`), as Play starts with the version here then too. A failed download is
/// tried again by Play, and by the next catalog that names a newer version. With none here,
/// there is nothing to load.
fn loads_here(here: Option<&str>, named: Option<(&str, bool)>, download_failed: bool) -> bool {
    here.is_some_and(|here| download_failed || named.is_none_or(|(named, on_disk)| !play_downloads(Some(here), named, on_disk)))
}

/// What the game in `pid` loads: its package when the catalog has one, in the version Play
/// would start it with (`loads_here`), or nothing yet, with the download started and the game
/// waiting for it. The catalog is fetched first unless a fetch began in the last
/// `FETCH_FOR_A_GAME_EVERY`, so a game started from its store's launcher takes a release
/// within minutes of its listing and not at the next six-hourly fetch. A package first listed
/// after the last fetch is not seen here. Once the download is in, a game turned on by hand
/// (`by_hand`) is turned on with those choices, and one Auto head tracking turned on is looked at
/// again; one that failed turns them on with the version here, where there is one (`failed`).
/// The package is the released one, or its dev build for a game Play started from the dev
/// build's tile (`line_for`).
pub fn ready_for(app: &AppHandle, pid: u32, by_hand: Option<(bool, bool)>) -> Result<Ready, Msg> {
    let packages = app.state::<Packages>();
    let Some(kept) = packages.catalog() else { return Ok(Ready::NoPackage) };
    let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
    if kept.for_exe(&exe).map_err(|e| e.to_string())?.is_none() {
        return Ok(Ready::NoPackage);
    }
    // Offline, or with the fetch refused, the catalog kept is used, and the Games page says why.
    if fetch_due(*packages.last_fetch.lock(), Instant::now()) {
        let _ = refresh(app, &Known::from_os().map_err(|e| e.to_string())?.catalog());
    }
    let catalog = packages.catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
    let Some(entry) = catalog.for_exe(&exe).map_err(|e| e.to_string())? else { return Ok(Ready::NoPackage) };
    let started = process::started(pid).map_err(|e| e.to_string())?;
    let line = line_for(&packages.dev_started.lock(), pid, started, crate::PRERELEASE_SHOWN);
    let store = packages.store()?;
    let here = store.current(entry, line).map_err(|e| e.to_string())?;
    let named = release_on(entry, line, early(app, entry)?)
        .map(|r| (r.version.as_str(), package::version_dir(store.root(), &entry.id, &r.version).join(package::MANIFEST_FILE).is_file()));
    let download_failed = failed_for(packages.downloads.lock().get(&(entry.id.clone(), line)), named.map(|(v, _)| v));
    if loads_here(here.as_ref().map(|i| i.manifest.version.as_str()), named, download_failed) {
        packages.waiting.lock().remove(&pid);
        let here = here.expect("loads_here is false with no version here");
        if download_failed && named.is_some_and(|(named, _)| named != here.manifest.version) {
            crate::applog::line(&format!("{} is turned on with {} {}, the version here: the newer one did not download", entry.game.name, entry.name, here.manifest.version));
        }
        return Ok(Ready::Package(here));
    }
    packages.waiting.lock().insert(pid, Waiting { started, by_hand, line });
    download(app, entry, line);
    let why = match packages.downloads.lock().get(&(entry.id.clone(), line)) {
        Some(Download::Failed(why, _)) => msg!("package.error.this_game", why = why.clone()),
        _ => msg!("enable.downloading", name = &entry.name),
    };
    note_while_waiting(app, pid, why.clone());
    Ok(Ready::Downloading(why))
}

/// The games the catalog has packages for, as the Games page lists games: under the backend
/// that loads each, its store ids those the catalog gives. In a build that shows pre-release
/// games (`prerelease_shown`), a package with a dev release is listed a second time as a
/// pre-release game, which is its dev build.
pub fn add_games(packages: &Catalog, listed: &mut [CatalogBackend], prerelease_shown: bool) {
    for id in unknown(packages, listed) {
        crate::applog::line_when_changed(&format!("package {id}"), &format!("a backend's manifest.toml has a [[package]] {id}, and the catalog has none by that id"));
    }
    for entry in &packages.packages {
        let Some(backend) = listed.iter_mut().find(|b| b.name == entry.kind.backend()) else { continue };
        // The package is the game's head tracking in place of a profile of the same backend,
        // whose anti-cheat and pre-release facts still hold for the game.
        let same = |g: &CatalogGame| g.exes.iter().any(|e| e.eq_ignore_ascii_case(&entry.game.exe));
        let profiled = backend.games.iter().position(same).map(|i| backend.games.remove(i));
        backend.games.retain(|g| !same(g));
        let profiled = profiled.as_ref();
        let modes = backend.packages.iter().find(|p| p.id == entry.id);
        let released = CatalogGame {
            name: entry.game.name.clone(),
            exes: vec![entry.game.exe.clone()],
            stores: StoreIds { steam: entry.game.steam, ..StoreIds::default() },
            refused_anticheat: profiled.and_then(|g| g.refused_anticheat),
            manual_anticheat: profiled.and_then(|g| g.manual_anticheat),
            no_anticheat: profiled.and_then(|g| g.no_anticheat.clone()),
            direct_start: profiled.and_then(|g| g.direct_start.clone()),
            prerelease: profiled.and_then(|g| g.prerelease.clone()),
            package: Some(entry.id.clone()),
            seen_in: modes.map(|p| p.seen_in.clone()).unwrap_or_default(),
            ..CatalogGame::default()
        };
        if let (true, Some(dev)) = (prerelease_shown, &entry.channels.dev) {
            backend.games.push(CatalogGame {
                // The Games page keys a game by its backend and name, so the two differ.
                name: format!("{} (dev build)", entry.game.name),
                prerelease: Some(format!("Dev build {} of {}", dev.version, entry.name)),
                dev_build: true,
                seen_in: modes.and_then(|p| p.dev_seen_in.clone()).unwrap_or_else(|| released.seen_in.clone()),
                ..released.clone()
            });
        }
        backend.games.push(released);
        backend.games.sort_by_key(|g| g.name.to_lowercase());
    }
}

/// The ids of the backends' `[[package]]` tables that no package of the catalog has.
fn unknown(packages: &Catalog, listed: &[CatalogBackend]) -> Vec<String> {
    let named = listed.iter().flat_map(|b| b.packages.iter().map(|p| &p.id));
    named.filter(|id| !packages.packages.iter().any(|e| e.id == **id)).cloned().collect()
}

/// One release of a package this build follows, and what of it is on this PC.
#[derive(Serialize)]
pub struct PackageView {
    id: String,
    name: String,
    game: String,
    /// The version the catalog names.
    latest: String,
    /// It is the package's dev build, which only a development build lists, beside the
    /// released package's own view.
    dev: bool,
    /// The version loaded next, when one is downloaded.
    here: Option<String>,
    /// `here` is a pre-release.
    here_prerelease: bool,
    /// The player has the package take its pre-releases.
    prereleases: bool,
    /// The version of the pre-release the catalog has now, whether or not the player takes it.
    prerelease: Option<String>,
    /// Bytes in and to come of a download running now.
    downloading: Option<(u64, u64)>,
    error: Option<Msg>,
}

/// The view of `release`, the one of `entry` that `line` holds: `here` is the version current
/// on that line, and `download` its download when one runs or failed.
fn view(entry: &Entry, line: Line, release: &Release, early: bool, here: Option<String>, download: Option<&Download>) -> PackageView {
    let (downloading, error) = match download {
        Some(Download::Running(progress)) => (Some((progress.done, progress.total)), None),
        Some(Download::Failed(why, _)) => (None, Some(why.clone())),
        None => (None, None),
    };
    PackageView {
        id: entry.id.clone(),
        name: entry.name.clone(),
        game: entry.game.name.clone(),
        latest: release.version.clone(),
        dev: line == Line::Development,
        here_prerelease: here.as_deref().is_some_and(|v| entry.is_prerelease(v)),
        here,
        prereleases: early,
        prerelease: entry.prerelease().map(|r| r.version.clone()),
        downloading,
        error,
    }
}

#[derive(Serialize)]
pub struct PackagesView {
    packages: Vec<PackageView>,
    /// Why the catalog could not be read or fetched; what Headstart kept is still used.
    catalog_error: Option<Msg>,
    /// What went wrong tidying the packages folder, or looking for updates.
    store_error: Option<Msg>,
}

#[tauri::command]
pub async fn package_state(app: AppHandle) -> Result<PackagesView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        let packages = app.state::<Packages>();
        let catalog_error = packages.catalog_error.lock().clone();
        let store_error = packages.store_error.lock().clone();
        let Some(catalog) = packages.catalog() else { return Ok(PackagesView { packages: Vec::new(), catalog_error, store_error }) };
        let store = packages.store()?;
        let mut out = Vec::new();
        for entry in &catalog.packages {
            let early = early(&app, entry)?;
            for (line, release) in followed(entry, crate::PRERELEASE_SHOWN, early) {
                // A current version that cannot be read is that tile's error, with its Try again
                // to put it right, and leaves every other tile its line.
                let (here, unreadable) = match store.current(entry, line) {
                    Ok(installed) => (installed.map(|i| i.manifest.version), None),
                    Err(e) => (None, Some(e.into())),
                };
                let mut view = view(entry, line, release, early, here, packages.downloads.lock().get(&(entry.id.clone(), line)));
                if view.downloading.is_none() && view.error.is_none() {
                    view.error = unreadable;
                }
                out.push(view);
            }
        }
        Ok(PackagesView { packages: out, catalog_error, store_error })
    })
    .await
    .map_err(|e| Msg::from(e.to_string()))?
}

/// Downloads a package the player asked for on its game's tile, after a download that failed
/// or for a dev build behind the catalog's: the released package, or with `dev` its dev build,
/// which only a development build of Headstart downloads. The catalog is fetched first: a dev
/// release's files are replaced by the next one's, so what an older catalog names may be gone.
#[tauri::command]
pub async fn download_package(app: AppHandle, id: String, dev: bool) -> Result<(), Msg> {
    if dev && !crate::PRERELEASE_SHOWN {
        return Err("Only a development build of HeadStart downloads a package's dev build".into());
    }
    tauri::async_runtime::spawn_blocking(move || {
        // Offline, the catalog kept is used, and the Games page says why.
        let _ = refresh(&app, &Known::from_os().map_err(|e| e.to_string())?.catalog());
        let catalog = app.state::<Packages>().catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
        let entry = catalog.get(&id).ok_or_else(|| msg!("package.error.not_listed", name = &id))?;
        download(&app, entry, line_of(dev));
        Ok(())
    })
    .await
    .map_err(|e| Msg::from(e.to_string()))?
}

/// The release that the player's choice of pre-releases (`on`) puts in place of the version `here`:
/// turned on, the pre-release that is out; turned off, the release in place of a pre-release. A
/// version that cannot be read is put right. `None` leaves what is here: nothing, which Play
/// downloads, the right version already, or a release the player went back to.
fn put_in_place<'a>(entry: &'a Entry, on: bool, here: Result<Option<&str>, ()>) -> Option<&'a Release> {
    let named = if on { entry.prerelease() } else { entry.channels.stable.as_ref() }?;
    let moves = match here {
        Ok(None) => false,
        Ok(Some(here)) => here != named.version && (on || entry.is_prerelease(here)),
        Err(()) => true,
    };
    moves.then_some(named)
}

/// Has the package `id` take its pre-releases too, or with `on` false only its releases, and
/// brings in the version that then is the one to load (`put_in_place`). One that is on this PC
/// is made current before this returns: Play takes a named version that is here and not current
/// for one the player went back from, and would leave it. The catalog is fetched after that,
/// for a pre-release put out since the last fetch. Refused while the package downloads, whose
/// version would become current after this.
#[tauri::command]
pub async fn follow_prereleases(app: AppHandle, id: String, on: bool) -> Result<(), Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        let packages = app.state::<Packages>();
        let catalog = packages.catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
        let entry = catalog.get(&id).ok_or_else(|| msg!("package.error.not_listed", name = &id))?;
        // Opened first, so a store the command line has open refuses the change whole.
        let store = packages.store()?;
        let game = game_key(entry);
        let edit = if on { Edit::Set { setting: Setting::PrereleaseGame(game) } } else { Edit::Reset { key: Key::PrereleaseGame { game } } };
        let here = |entry: &Entry| store.current(entry, Line::Released).map(|i| i.map(|i| i.manifest.version)).map_err(|_| ());
        // The download at the end is made for what was asked for here, whatever the fetch then names:
        // it checks the files of a version made current here too, and one still here costs nothing.
        let wanted = {
            let mut downloads = packages.downloads.lock();
            let key = (id.clone(), Line::Released);
            if matches!(downloads.get(&key), Some(Download::Running(_))) {
                return Err(msg!("package.error.downloading"));
            }
            app.state::<App>().change_settings(&edit).map_err(|e| e.message)?;
            // A download that failed was of the version the choice before this one named.
            let had_failed = downloads.remove(&key).is_some();
            let here = here(entry);
            let release = put_in_place(entry, on, here.as_ref().map(Option::as_deref).map_err(|_| ()));
            if let Some(release) = release {
                if package::version_dir(store.root(), &id, &release.version).join(package::MANIFEST_FILE).is_file() {
                    // The download below tries it again, and its failure shows on the tile.
                    if let Err(e) = store.make_current(&id, &release.version, Line::Released) {
                        crate::applog::line(&format!("package {id}: {} could not be made current: {e}", release.version));
                    }
                }
            }
            // With nothing here, a game that is running may be waiting for the one that failed.
            release.is_some() || (had_failed && here == Ok(None))
        };
        crate::applog::line(&format!("package {id}: pre-releases {}", if on { "on" } else { "off" }));
        // The choice is made, and a window that does not hear of it reads it with the packages.
        if let Err(e) = app.emit("settings-changed", ()) {
            crate::applog::line(&format!("telling HeadStart's window the settings changed: {e}"));
        }
        // Offline, the catalog kept is used, and the Games page says why.
        let _ = refresh(&app, &Known::from_os().map_err(|e| e.to_string())?.catalog());
        let catalog = packages.catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
        let entry = catalog.get(&id).ok_or_else(|| msg!("package.error.not_listed", name = &id))?;
        if wanted || put_in_place(entry, on, here(entry).as_ref().map(Option::as_deref).map_err(|_| ())).is_some() {
            download(&app, entry, Line::Released);
        }
        Ok(())
    })
    .await
    .map_err(|e| Msg::from(e.to_string()))?
}

/// Deletes what was downloaded of one package's line (`only`), or of every package. Refused
/// while a package downloads, and while a game whose package would go is running: a game
/// that has loaded its package holds the files open, and they could not be deleted.
fn delete_downloaded(app: &AppHandle, only: Option<(&str, Line)>) -> Result<(), Msg> {
    let packages = app.state::<Packages>();
    let Some(_one) = packages.one_download.try_lock() else {
        return Err(msg!("package.error.downloading"));
    };
    let going = |id: &str| only.is_none_or(|(one, _)| one == id);
    if let Some(catalog) = packages.catalog() {
        let running = process::list_all().map_err(|e| e.to_string())?;
        let open = catalog.packages.iter().find(|e| going(&e.id) && running.iter().any(|(_, exe)| exe.eq_ignore_ascii_case(&e.game.exe)));
        if let Some(entry) = open {
            return Err(msg!("package.error.running", game = &entry.game.name, name = &entry.name));
        }
    }
    let store = packages.store()?;
    let left = match only {
        Some((id, line)) => store.delete(id, line),
        None => store.delete_all(),
    };
    // A download that failed is of a package that is no longer here to be put right.
    packages.downloads.lock().retain(|(id, line), d| matches!(d, Download::Running(_)) || only.is_some_and(|one| one != (id.as_str(), *line)));
    let left = left.map_err(|e| e.to_string())?;
    if left.is_empty() {
        Ok(())
    } else {
        Err(msg!("package.error.left").because(left.join("; ")))
    }
}

/// Deletes what was downloaded of a package the player asked to delete from its game's tile:
/// the released package, or with `dev` its dev build. Play downloads it again.
#[tauri::command]
pub async fn delete_package(app: AppHandle, id: String, dev: bool) -> Result<(), Msg> {
    let line = line_of(dev);
    tauri::async_runtime::spawn_blocking(move || delete_downloaded(&app, Some((&id, line)))).await.map_err(|e| Msg::from(e.to_string()))?
}

/// Deletes every downloaded package, for the Settings page.
#[tauri::command]
pub async fn delete_packages(app: AppHandle) -> Result<(), Msg> {
    tauri::async_runtime::spawn_blocking(move || delete_downloaded(&app, None)).await.map_err(|e| Msg::from(e.to_string()))?
}

/// The bytes the downloaded packages take on this PC.
#[tauri::command]
pub async fn packages_size(app: AppHandle) -> Result<u64, String> {
    tauri::async_runtime::spawn_blocking(move || app.state::<Packages>().store()?.size().map_err(|e| e.to_string())).await.map_err(|e| e.to_string())?
}

/// The settings list of the package `id` as it is on this PC, on the released line or with
/// `dev` its dev build's, and the folder its settings file is in. `None` for a version that
/// ships no list: it has no settings Headstart can show.
fn settings_of(app: &AppHandle, id: &str, dev: bool) -> Result<Option<(Schema, PathBuf)>, Msg> {
    app.state::<App>().ready()?;
    if dev && !crate::PRERELEASE_SHOWN {
        return Err("Only a development build of HeadStart shows a package's dev build".into());
    }
    let packages = app.state::<Packages>();
    let catalog = packages.catalog().ok_or_else(|| msg!("package.error.no_catalog"))?;
    let entry = catalog.get(id).ok_or_else(|| msg!("package.error.not_listed", name = id))?;
    let line = line_of(dev);
    let here = packages.store()?.current(entry, line).map_err(|e| e.to_string())?;
    let here = here.ok_or_else(|| msg!("package.error.not_here", name = &entry.name))?;
    let file = here.dir.join(settings::SETTINGS_FILE);
    let text = match std::fs::read_to_string(&file) {
        Ok(text) => text,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(format!("reading {}: {e}", file.display()).into()),
    };
    let schema = Schema::parse(&text, &file.display().to_string()).map_err(|e| e.to_string())?;
    let backend = entry.kind.backend();
    let backends = crate::games::backends(app)?;
    let dll = backends
        .list
        .iter()
        .find(|b| b.name == backend)
        .and_then(|b| b.dll.as_ref().or(b.dll_x86.as_ref()))
        .ok_or_else(|| format!("HeadStart has no {backend} backend to load {} with", entry.name))?;
    let place = Place::for_dll(dll, Known::from_os().map_err(|e| e.to_string())?).map_err(|e| e.to_string())?;
    let data = place.package_data(Path::new(&entry.game.exe)).map_err(|e| e.to_string())?;
    Ok(Some((schema, data)))
}

/// A package's own settings, for its game's tile: the rows the package lists and what its
/// settings file holds for each. `None` when the version here lists none.
#[tauri::command]
pub async fn package_settings(app: AppHandle, id: String, dev: bool) -> Result<Option<SettingsView>, String> {
    tauri::async_runtime::spawn_blocking(move || match settings_of(&app, &id, dev)? {
        Some((schema, data)) => settings::view(&schema, &data, &crate::options::defaults_ini()?).map(Some).map_err(|e| e.to_string()),
        None => Ok(None),
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Writes `edits` into a package's settings file, which must still be the one `expected` names.
#[tauri::command]
pub async fn package_set_settings(app: AppHandle, id: String, dev: bool, expected: Option<String>, edits: Vec<RowEdit>) -> Result<SettingsView, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (schema, data) = settings_of(&app, &id, dev)?.ok_or("this version of the package lists no settings")?;
        settings::set(&schema, &data, &crate::options::defaults_ini()?, expected.as_deref(), &edits).map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use headstart_core::catalog::SeenIn;
    use headstart_core::manifest::PackageSeen;

    use super::*;

    #[test]
    fn a_settled_download_leaves_a_newer_download_of_its_key_running() {
        let packages = Packages::default();
        let key = ("zomboid".to_string(), Line::Released);
        let running = |p: &Packages| matches!(p.downloads.lock().get(&key), Some(Download::Running(_)));
        packages.downloads.lock().insert(key.clone(), Download::Running(Progress { done: 0, total: 0 }));
        drop(Ended { packages: &packages, key: key.clone(), version: "0.3.0".into(), settled: true });
        assert!(running(&packages), "another download's Running was marked failed");
        drop(Ended { packages: &packages, key: key.clone(), version: "0.3.0".into(), settled: false });
        assert!(matches!(packages.downloads.lock().get(&key), Some(Download::Failed(..))));
    }

    fn catalog() -> Catalog {
        Catalog::parse(
            r#"{"schema": 1, "sequence": 1, "packages": [{
                "id": "zomboid", "repo": "itsloopyo/zomboid", "name": "Zomboid Head Tracking",
                "game": {"name": "Project Zomboid", "exe": "ProjectZomboid64.exe", "steam": 108600},
                "kind": "java-agent",
                "channels": {"stable": {"version": "0.3.0", "manifest": {
                    "url": "https://github.com/itsloopyo/zomboid/releases/download/v0.3.0/cameraunlock-package.toml",
                    "sha256": "0000000000000000000000000000000000000000000000000000000000000000", "size": 10}}}
            }]}"#,
        )
        .unwrap()
    }

    fn entry(stable: Option<&str>) -> Entry {
        on_both(stable, None)
    }

    fn on_both(stable: Option<&str>, dev: Option<&str>) -> Entry {
        let mut e = catalog().packages.remove(0);
        let listed = e.channels.stable.clone().unwrap();
        let release = |v: &str| Release { version: v.into(), ..listed.clone() };
        (e.channels.stable, e.channels.dev) = (stable.map(release), dev.map(release));
        e
    }

    #[test]
    fn only_the_version_the_catalog_named_is_updated() {
        let (old, new) = (entry(Some("0.3.0")), entry(Some("0.4.0")));
        assert!(updates(Some(&old), &new, "0.3.0", Line::Released, false));
        assert!(!updates(Some(&new), &new, "0.4.0", Line::Released, false), "nothing new");
        assert!(!updates(Some(&old), &new, "0.2.0", Line::Released, false), "a rollback stays");
        assert!(!updates(Some(&old), &new, "0.3.1-dev.5", Line::Released, false), "a dev install stays");
        assert!(!updates(None, &new, "0.3.0", Line::Released, false), "no catalog before says what was named");
        assert!(!updates(Some(&old), &entry(None), "0.3.0", Line::Released, false), "the catalog names no stable version now");
    }

    #[test]
    fn play_starts_a_game_with_the_version_here_and_never_with_none() {
        let e = entry(Some("0.4.0"));
        let why = &msg!("package.error.download_version", name = "Zomboid Head Tracking", version = "0.4.0").because("the server said 404");
        assert_eq!(starts_with(&e, Some("0.4.0"), None), Ok(None));
        assert_eq!(
            starts_with(&e, Some("0.3.0"), Some(why)),
            Ok(Some(format!("Play starts Project Zomboid with Zomboid Head Tracking 0.3.0, the version here: {why}"))),
            "an update that did not download leaves the game its old version"
        );
        assert_eq!(
            starts_with(&e, None, Some(why)),
            Err(msg!("package.error.not_started", name = "Zomboid Head Tracking", why = why.clone()))
        );
        assert_eq!(
            starts_with(&e, None, None),
            Err(msg!("package.error.deleted", name = "Zomboid Head Tracking"))
        );
    }

    #[test]
    fn play_downloads_the_named_version_unless_the_player_went_back_from_it() {
        assert!(play_downloads(None, "0.4.0", false), "never downloaded");
        assert!(play_downloads(None, "0.4.0", true), "on disk, and nothing current can be loaded");
        assert!(!play_downloads(Some("0.4.0"), "0.4.0", true), "nothing new");
        assert!(play_downloads(Some("0.3.0"), "0.4.0", false), "an update missed or failed before");
        assert!(!play_downloads(Some("0.3.0"), "0.4.0", true), "a rollback stays");
        assert!(play_downloads(Some("0.3.0"), "0.5.0", false), "until a version the player has not had is out");
    }

    #[test]
    fn a_game_turned_on_outside_play_fetches_the_catalog_only_once_the_last_fetch_is_old() {
        let now = Instant::now();
        assert!(fetch_due(None, now), "never fetched");
        assert!(!fetch_due(Some(now), now), "Play's fetch a moment ago stands");
        assert!(!fetch_due(Some(now - FETCH_FOR_A_GAME_EVERY + Duration::from_secs(1)), now));
        assert!(fetch_due(Some(now - FETCH_FOR_A_GAME_EVERY), now));
    }

    #[test]
    fn a_game_started_outside_play_loads_what_play_would_start_it_with() {
        assert!(!loads_here(None, Some(("0.4.0", false)), false), "nothing here: it waits for the download");
        assert!(!loads_here(None, Some(("0.4.0", false)), true), "nothing here, even after a failed download");
        assert!(loads_here(Some("0.4.0"), Some(("0.4.0", true)), false), "the named version is here");
        assert!(!loads_here(Some("0.3.0"), Some(("0.4.0", false)), false), "a newer version is listed: it waits for it");
        assert!(loads_here(Some("0.3.0"), Some(("0.4.0", false)), true), "and takes the version here once that download failed");
        assert!(loads_here(Some("0.3.0"), Some(("0.4.0", true)), false), "a rollback stays");
        assert!(loads_here(Some("0.3.0"), None, false), "the catalog took the release down");
    }

    #[test]
    fn each_line_is_updated_only_to_its_own_release() {
        let (first, second) = (on_both(Some("0.3.0"), Some("0.3.1-dev.5")), on_both(Some("0.3.0"), Some("0.3.1-dev.6")));
        assert!(updates(Some(&first), &second, "0.3.1-dev.5", Line::Development, false));
        assert!(!updates(Some(&first), &second, "0.3.0", Line::Released, false), "the released package never takes a dev release");
        assert!(!updates(Some(&entry(Some("0.3.0"))), &first, "0.3.0", Line::Development, false), "a stable version is not a dev build's to update");
        assert!(!updates(Some(&second), &entry(Some("0.4.0")), "0.3.1-dev.6", Line::Development, false), "the dev release was taken down, and stable does not stand in");
        assert!(updates(Some(&second), &on_both(Some("0.4.0"), Some("0.3.1-dev.6")), "0.3.0", Line::Released, false));
    }

    #[test]
    fn a_dev_release_is_followed_beside_the_stable_one_only_where_pre_release_is_shown() {
        let lines = |e: &Entry, shown: bool| followed(e, shown, false).into_iter().map(|(l, r)| (l, r.version.clone())).collect::<Vec<_>>();
        let both = on_both(Some("0.3.0"), Some("0.3.1-dev.5"));
        assert_eq!(lines(&both, false), [(Line::Released, "0.3.0".to_string())]);
        assert_eq!(lines(&both, true), [(Line::Released, "0.3.0".to_string()), (Line::Development, "0.3.1-dev.5".to_string())]);
        assert_eq!(lines(&entry(Some("0.3.0")), true), [(Line::Released, "0.3.0".to_string())], "no dev release, so no dev build");
        let only_dev = on_both(None, Some("0.3.1-dev.5"));
        assert!(lines(&only_dev, false).is_empty());
        assert_eq!(lines(&only_dev, true), [(Line::Development, "0.3.1-dev.5".to_string())]);
    }

    #[test]
    fn a_package_s_two_views_each_say_what_is_on_their_own_line() {
        let both = on_both(Some("0.3.0"), Some("0.3.1-dev.5"));
        let downloads = BTreeMap::from([(("zomboid".to_string(), Line::Development), Download::Running(Progress { done: 1, total: 4 }))]);
        let here = |line: Line| (line == Line::Released).then(|| "0.3.0".to_string());
        let views: Vec<_> =
            followed(&both, true, false).into_iter().map(|(line, r)| view(&both, line, r, false, here(line), downloads.get(&("zomboid".to_string(), line)))).collect();
        let [released, dev] = views.as_slice() else { panic!("two views") };
        assert_eq!((released.dev, released.latest.as_str(), released.here.as_deref(), released.downloading), (false, "0.3.0", Some("0.3.0"), None));
        assert_eq!((dev.dev, dev.latest.as_str(), dev.here.as_deref(), dev.downloading), (true, "0.3.1-dev.5", None, Some((1, 4))));
        assert_eq!((dev.id.as_str(), released.id.as_str()), ("zomboid", "zomboid"));
        let failed = Download::Failed("the server said 404".into(), None);
        assert_eq!(view(&both, Line::Released, both.channels.stable.as_ref().unwrap(), false, None, Some(&failed)).error, Some("the server said 404".into()));
    }

    #[test]
    fn pre_releases_come_in_place_of_the_release_only_while_they_are_the_later_build() {
        let named = |e: &Entry, early: bool| release_on(e, Line::Released, early).map(|r| r.version.clone());
        let nightly = "0.7.0-nightly.20261223.f28bd3d59";
        let ahead = on_both(Some("0.7.0"), Some(nightly));
        assert_eq!(named(&ahead, false).as_deref(), Some("0.7.0"), "nobody gets one without asking");
        assert_eq!(named(&ahead, true).as_deref(), Some(nightly));
        let overtaken = on_both(Some("0.7.1"), Some(nightly));
        assert_eq!(named(&overtaken, true).as_deref(), Some("0.7.1"), "the release that followed takes its place");
        assert_eq!(named(&entry(Some("0.7.0")), true).as_deref(), Some("0.7.0"), "no dev release");

        assert!(updates(Some(&entry(Some("0.7.0"))), &ahead, "0.7.0", Line::Released, true), "the first pre-release after the choice");
        assert!(!updates(Some(&entry(Some("0.7.0"))), &ahead, "0.7.0", Line::Released, false));
        assert!(updates(Some(&ahead), &on_both(Some("0.7.0"), Some("0.7.0-nightly.20261224.0000000")), nightly, Line::Released, true), "the next one");
        assert!(updates(Some(&ahead), &overtaken, nightly, Line::Released, true), "and the release after it");
        assert_eq!(followed(&ahead, false, true).len(), 1, "a release build lists the game once, pre-releases or not");
    }

    #[test]
    fn changing_the_choice_puts_its_version_in_place_and_leaves_a_release_the_player_went_back_to() {
        let nightly = "0.7.0-nightly.2";
        let e = on_both(Some("0.7.0"), Some(nightly));
        let placed = |e: &Entry, on: bool, here: Result<Option<&str>, ()>| put_in_place(e, on, here).map(|r| r.version.clone());
        assert_eq!(placed(&e, true, Ok(Some("0.7.0"))).as_deref(), Some(nightly));
        assert_eq!(placed(&e, true, Ok(Some(nightly))), None, "already here");
        assert_eq!(placed(&e, true, Ok(None)), None, "nothing here: Play downloads it");
        assert_eq!(placed(&e, false, Ok(Some(nightly))).as_deref(), Some("0.7.0"));
        assert_eq!(placed(&e, false, Ok(Some("0.7.0-nightly.1"))).as_deref(), Some("0.7.0"), "an earlier pre-release");
        assert_eq!(placed(&e, false, Err(())).as_deref(), Some("0.7.0"), "what cannot be read is put right");
        assert_eq!(placed(&e, false, Ok(Some("0.6.6"))), None, "a rollback stays");
        assert_eq!(placed(&entry(Some("0.7.0")), true, Ok(Some("0.6.6"))), None, "a rollback stays while no pre-release is out");
    }

    /// A version is published to be tried under the number it is released with.
    #[test]
    fn a_version_out_to_be_tried_is_a_pre_release_until_it_is_promoted() {
        let tried = on_both(Some("0.7.0"), Some("0.7.1"));
        let promoted = on_both(Some("0.7.1"), Some("0.7.0-nightly.1"));
        let shown = |e: &Entry, early: bool| {
            let v = view(e, Line::Released, release_on(e, Line::Released, early).unwrap(), early, Some("0.7.1".into()), None);
            (v.latest, v.prerelease, v.here_prerelease)
        };
        assert_eq!(shown(&tried, true), ("0.7.1".into(), Some("0.7.1".into()), true));
        assert_eq!(put_in_place(&tried, false, Ok(Some("0.7.1"))).map(|r| r.version.as_str()), Some("0.7.0"), "turned off, it goes back");
        assert_eq!(shown(&promoted, true), ("0.7.1".into(), None, false), "the same build, now released");
        assert_eq!(put_in_place(&promoted, false, Ok(Some("0.7.1"))), None);
    }

    #[test]
    fn a_failed_download_stands_only_for_the_version_it_was_of() {
        let failed = Download::Failed("the server said 404".into(), Some("0.7.0-nightly.2".into()));
        assert!(failed_for(Some(&failed), Some("0.7.0-nightly.2")));
        assert!(!failed_for(Some(&failed), Some("0.7.0-nightly.3")), "a game turned on now waits for the newer one");
        assert!(failed_for(Some(&Download::Failed("no thread".into(), None)), Some("0.7.0-nightly.3")));
        assert!(!failed_for(None, Some("0.7.0-nightly.2")));

        assert!(follows_a_failure(Some(&failed), "0.7.0-nightly.1", Some("0.7.0-nightly.3")), "updates go on after one that failed");
        assert!(!follows_a_failure(Some(&failed), "0.7.0-nightly.1", Some("0.7.0-nightly.2")), "the same one is not tried at every fetch");
        assert!(!follows_a_failure(Some(&failed), "0.7.0", Some("0.7.0")));
        assert!(!follows_a_failure(None, "0.7.0-nightly.1", Some("0.7.0-nightly.3")));
    }

    #[test]
    fn a_view_says_when_the_version_here_is_a_pre_release() {
        let both = on_both(Some("0.7.0"), Some("0.7.0-nightly.1"));
        let shown = |early: bool, here: &str| {
            let v = view(&both, Line::Released, release_on(&both, Line::Released, early).unwrap(), early, Some(here.into()), None);
            (v.dev, v.latest, v.prereleases, v.prerelease, v.here_prerelease)
        };
        assert_eq!(shown(true, "0.7.0-nightly.1"), (false, "0.7.0-nightly.1".into(), true, Some("0.7.0-nightly.1".into()), true));
        assert_eq!(shown(false, "0.7.0"), (false, "0.7.0".into(), false, Some("0.7.0-nightly.1".into()), false));
    }

    #[test]
    fn only_a_game_play_started_from_the_dev_tile_loads_the_dev_build() {
        let dev_started = BTreeMap::from([(40, 1000)]);
        assert_eq!(line_for(&dev_started, 40, 1000, true), Line::Development);
        assert_eq!(line_for(&dev_started, 41, 1000, true), Line::Released, "a game started any other way");
        assert_eq!(line_for(&dev_started, 40, 2000, true), Line::Released, "a later process given the same id");
        assert_eq!(line_for(&dev_started, 40, 1000, false), Line::Released, "a release build never loads a dev build");
        assert_eq!(line_for(&BTreeMap::new(), 40, 1000, true), Line::Released);
    }

    fn profiled(name: &str, exe: &str) -> CatalogGame {
        CatalogGame { name: name.into(), exes: vec![exe.into()], ..CatalogGame::default() }
    }

    #[test]
    fn a_package_s_game_is_listed_under_its_backend_in_place_of_a_profile_for_the_same_exe() {
        let catalog = catalog();
        let entry = &catalog.packages[0];
        let old = CatalogGame { manual_anticheat: Some("PunkBuster"), prerelease: Some("the aim is off".into()), ..profiled("Old profile", &entry.game.exe.to_uppercase()) };
        let mut listed = vec![
            CatalogBackend { name: "unreal".into(), label: "Unreal".into(), games: Vec::new(), others: Vec::new(), packages: Vec::new() },
            CatalogBackend { name: "java".into(), label: "Java".into(), games: vec![profiled("Zzz", "zzz.exe"), old], others: Vec::new(), packages: Vec::new() },
        ];
        add_games(&catalog, &mut listed, true);
        assert!(listed[0].games.is_empty());
        let names: Vec<_> = listed[1].games.iter().map(|g| (g.name.as_str(), g.package.as_deref())).collect();
        assert_eq!(names, [(entry.game.name.as_str(), Some(entry.id.as_str())), ("Zzz", None)], "no dev release, so no dev build is listed");
        let game = &listed[1].games[0];
        assert_eq!(game.stores.steam, entry.game.steam);
        assert_eq!((game.manual_anticheat, game.prerelease.as_deref()), (Some("PunkBuster"), Some("the aim is off")), "the profile's facts stay");
        assert!(!game.dev_build);
        assert!(game.seen_in.is_empty());

        // What it was seen in is said in the backend's manifest.
        listed[1].packages = vec![
            PackageSeen { id: "another".into(), seen_in: vec![SeenIn::Stereo], dev_seen_in: None },
            PackageSeen { id: entry.id.clone(), seen_in: vec![SeenIn::Vr], dev_seen_in: None },
        ];
        add_games(&catalog, &mut listed, true);
        assert_eq!(listed[1].games[0].seen_in, [SeenIn::Vr]);
        assert_eq!(unknown(&catalog, &listed), ["another"]);
    }

    #[test]
    fn both_zomboid_builds_appear_in_the_vr_and_3d_lists() {
        let mut catalog = catalog();
        let mut entry = on_both(Some("0.8.0"), Some("0.8.1-dev.1"));
        entry.id = "project-zomboid-headtracking".into();
        catalog.packages = vec![entry];
        let manifest = include_str!("../../native/java/manifest.toml");
        let java = headstart_core::manifest::parse("java", std::path::Path::new("manifest.toml"), manifest).unwrap();
        for shown in [false, true] {
            let packages = java.packages.clone();
            let mut listed = [CatalogBackend { name: "java".into(), label: "Java".into(), games: Vec::new(), others: Vec::new(), packages }];
            add_games(&catalog, &mut listed, shown);
            let games = &listed[0].games;
            assert_eq!(games.len(), if shown { 2 } else { 1 });
            assert!(!games[0].dev_build);
            assert_eq!(games[0].seen_in, [SeenIn::Stereo, SeenIn::Vr]);
            if shown {
                assert!(games[1].dev_build);
                assert_eq!(games[1].seen_in, [SeenIn::Stereo, SeenIn::Vr]);
            }
        }
    }

    #[test]
    fn a_package_s_dev_build_is_listed_as_a_second_pre_release_game_only_where_pre_release_is_shown() {
        let mut catalog = catalog();
        catalog.packages = vec![on_both(Some("0.3.0"), Some("0.3.1-dev.5"))];
        let listed = |shown: bool| {
            let old = CatalogGame { manual_anticheat: Some("PunkBuster"), ..profiled("Old profile", "ProjectZomboid64.exe") };
            let packages = vec![PackageSeen { id: "zomboid".into(), seen_in: vec![], dev_seen_in: Some(vec![SeenIn::Vr]) }];
            let mut listed = vec![CatalogBackend { name: "java".into(), label: "Java".into(), games: vec![old], others: Vec::new(), packages }];
            add_games(&catalog, &mut listed, shown);
            listed.remove(0).games
        };
        let release_build = listed(false);
        assert_eq!(release_build.iter().map(|g| (g.name.as_str(), g.dev_build, g.prerelease.as_deref())).collect::<Vec<_>>(), [("Project Zomboid", false, None)]);

        let games = listed(true);
        assert_eq!(games[0], release_build[0], "the released game is the one a release build lists");
        assert!(games[0].seen_in.is_empty());
        let dev = &games[1];
        assert_eq!(dev.seen_in, [SeenIn::Vr]);
        assert_eq!(games.len(), 2);
        assert_eq!((dev.name.as_str(), dev.dev_build), ("Project Zomboid (dev build)", true));
        assert_eq!(dev.prerelease.as_deref(), Some("Dev build 0.3.1-dev.5 of Zomboid Head Tracking"));
        assert_eq!((&dev.exes, &dev.stores, dev.package.as_deref()), (&games[0].exes, &games[0].stores, Some("zomboid")));
        assert_eq!(dev.manual_anticheat, Some("PunkBuster"), "the profile's anti-cheat holds for the dev build too");
    }
}
