// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! One of the old standalone head-tracking mods in a game Headstart handles: Headstart offers to
//! take it out (`oldmod-found`), and on the player's yes closes the game as its own close
//! button would, removes the mod (`headstart_core::oldmods`), and starts the game again the way
//! it was started so Headstart attaches to it clean. A no is kept per game in settings.toml.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

use headstart_core::oldmods::{self, Done, Found};
use headstart_core::locale::Msg;
use headstart_core::profiled::Profiled;
use headstart_core::{msg, process, stores};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager, State};

use crate::games::{backend_of, backends};
use crate::launch::{catalog_game, start_direct, store_installs, Start};
use crate::packages::Packages;
use crate::relays::{load_backend, Load};
use crate::settings::{self, Edit, Key, Setting};
use crate::{auto, App};

/// How long a process no profile names is looked at again, and how often.
const UNTOLD_FOR: Duration = Duration::from_secs(120);
const UNTOLD_EVERY: Duration = Duration::from_secs(15);
/// How long a game gets to close after it is asked to.
const CLOSE_WAIT: Duration = Duration::from_secs(30);
/// How long after a restart Headstart waits for the game's window to turn it on.
const RESTART_WAIT: Duration = Duration::from_secs(180);
const LOOK_EVERY: Duration = Duration::from_secs(2);

/// What having both the old mod and Headstart's backend in one game does. Both hook the
/// game's camera, and the old mod listens on the tracker's port itself.
fn both_loaded() -> Msg {
    msg!("oldmod.rust.both_loaded")
}

/// The dialog's question, as the `oldmod-found` event carries it.
#[derive(Debug, Clone, Serialize)]
pub struct Offer {
    /// "<backend>/<game name>", as the catalog keys games.
    pub game_key: String,
    pub game_name: String,
    pub pid: u32,
    /// The mod's name as its installer calls it, several joined with commas.
    pub mod_name: String,
    /// Its files that load into the game, relative to `place`.
    pub files: Vec<String>,
    /// Where they are, as `Found::place` says.
    pub place: Msg,
    /// Why Headstart cannot take this one out, when it cannot (an installer it does not undo, or
    /// a patched game file with nothing clean to put back), and what to do; then the dialog
    /// offers only to keep it.
    pub cannot_remove: Option<Msg>,
    pub both_loaded_note: Msg,
    #[serde(skip)]
    exe: PathBuf,
    /// The game's command line as it runs, for starting it again from its executable.
    #[serde(skip)]
    args: Vec<String>,
}

/// What the watcher knows. Each game is looked at once; a process no profile names yet is
/// looked at again for a while, since a game's window can be up before its engine loads.
#[derive(Default)]
pub struct Watch {
    /// When each process was first seen, and when it is looked at next; `None` once settled.
    looked: Mutex<BTreeMap<u32, (Instant, Option<Instant>)>>,
    offers: Mutex<BTreeMap<u32, Offer>>,
    /// Games started again after their old mod came out, by executable, to turn on once their
    /// window is up.
    restarted: Mutex<Vec<(PathBuf, Instant)>>,
    /// An uninstall is running; one at a time.
    busy: Mutex<()>,
}

fn lopari_receipts() -> Result<PathBuf, String> {
    Ok(dirs::config_dir().ok_or("Windows gave HeadStart no roaming app data folder")?.join("Lopari").join("receipts"))
}

/// Where removed files are kept: `<Headstart's app data>\old-mods`.
fn keep_dir() -> Result<PathBuf, String> {
    Ok(settings::dir()?.join("old-mods"))
}

/// The catalog key and game name of the profiled game in `pid`, or `None` when no profile
/// names it or it is a pre-release game this build parks (Headstart does not handle it, so it
/// does not offer anything there).
fn profiled_game(app: &AppHandle, pid: u32) -> Result<Option<(String, String)>, String> {
    let backends = backends(app)?;
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    let (Some(dll), Some(profile)) = (id.dll, id.info.profile) else { return Ok(None) };
    if headstart_core::profiled::parked(&profile, crate::PRERELEASE_SHOWN).is_some() {
        return Ok(None);
    }
    let Profiled::Named { game, .. } = profile else { return Ok(None) };
    let backend = backend_of(&backends, &dll);
    Ok(Some((format!("{}/{}", backend.name, game), game)))
}

/// What one process holds: not a game a profile names (yet), a profiled game with nothing
/// of ours, or one with an old mod and what the dialog says of it.
#[allow(clippy::large_enum_variant, reason = "one per process looked at, never stored")]
enum Look {
    Unprofiled,
    Clean,
    Mod(Offer),
}

fn look_at(app: &AppHandle, pid: u32, exe: &Path) -> Result<Look, String> {
    let Some((game_key, game_name)) = profiled_game(app, pid)? else { return Ok(Look::Unprofiled) };
    let Some(found) = oldmods::find(exe, &lopari_receipts()?).map_err(|e| e.to_string())? else { return Ok(Look::Clean) };
    let args = headstart_core::java::arguments_of(pid).map_err(|e| e.to_string())?;
    Ok(Look::Mod(Offer {
        game_key,
        game_name,
        pid,
        mod_name: found.names.join(", "),
        files: found.loads.clone(),
        place: found.place.clone(),
        cannot_remove: if !found.unsupported.is_empty() {
            Some(msg!("oldmod.rust.unsupported").because(found.unsupported.join("; ")))
        } else {
            found.blocked.iter().cloned().reduce(|first, second| msg!("text.sentences", first = first, second = second))
        },
        both_loaded_note: both_loaded(),
        exe: exe.to_path_buf(),
        args,
    }))
}

/// Why Headstart will not turn head tracking on in the game running from `exe`: one of our old
/// mods is installed beside it, or Headstart could not tell whether one is.
pub fn refusal(exe: &Path) -> Option<Msg> {
    let receipts = match lopari_receipts() {
        Ok(r) => r,
        Err(e) => return Some(msg!("oldmod.rust.unchecked").because(e)),
    };
    match oldmods::find(exe, &receipts) {
        Ok(None) => None,
        Ok(Some(found)) => Some(msg!("oldmod.rust.installed", mod = found.names.join(", "))),
        Err(e) => Some(msg!("oldmod.rust.unchecked").because(e)),
    }
}

fn step(app: &AppHandle) {
    let state = app.state::<App>();
    if state.ready().is_err() {
        return;
    }
    let Ok(listed) = process::list_windowed() else { return };
    let watch = app.state::<Watch>();
    {
        let running = |pid: &u32| listed.iter().any(|p| p.pid == *pid);
        watch.looked.lock().retain(|pid, _| running(pid));
        watch.offers.lock().retain(|pid, _| running(pid));
        watch.restarted.lock().retain(|(_, at)| at.elapsed() < RESTART_WAIT);
    }
    for p in &listed {
        let Some(exe) = p.exe_path.as_ref().map(PathBuf::from) else { continue };
        let restarted = watch.restarted.lock().iter().any(|(e, _)| e == &exe);
        if restarted {
            turn_on_restarted(app, p.pid, &exe);
        }
        let first = {
            let mut looked = watch.looked.lock();
            let now = Instant::now();
            let (first, next) = *looked.entry(p.pid).or_insert((now, Some(now)));
            if next.is_none_or(|at| at > now) {
                continue;
            }
            first
        };
        let settle = |watch: &Watch| {
            watch.looked.lock().insert(p.pid, (first, None));
        };
        match look_at(app, p.pid, &exe) {
            Ok(Look::Unprofiled) => {
                let next = (first.elapsed() < UNTOLD_FOR).then(|| Instant::now() + UNTOLD_EVERY);
                watch.looked.lock().insert(p.pid, (first, next));
            }
            Ok(Look::Clean) => settle(&watch),
            Ok(Look::Mod(offer)) => {
                settle(&watch);
                // Settings Headstart cannot read are shown on their own page; until they are
                // fixed it cannot tell a kept game from another, so it does not ask.
                if state.settings_with(|f| f.keeps_old_mod(&offer.game_key)).unwrap_or(true) {
                    continue;
                }
                watch.offers.lock().insert(p.pid, offer.clone());
                app.emit("oldmod-found", &offer).expect("emitting oldmod-found");
                crate::tray::show(app);
            }
            // A process this one may not read (one running elevated) has its reason in the
            // games list. Anything else is said in its row, and Auto head tracking leaves it alone.
            Err(e) => {
                settle(&watch);
                if process::probe(p.pid).is_ok() {
                    state.auto_done.lock().insert(p.pid, Some(msg!("oldmod.rust.unchecked").because(e)));
                }
            }
        }
    }
}

/// The game started again after its old mod came out is turned on as Auto head tracking would,
/// unless Auto head tracking is on and does it itself.
fn turn_on_restarted(app: &AppHandle, pid: u32, exe: &Path) {
    let state = app.state::<App>();
    // Unreadable settings leave Auto head tracking off, so the restarted game is turned on here.
    if state.settings_with(settings::File::auto_on).unwrap_or(false) || state.auto_done.lock().contains_key(&pid) {
        return;
    }
    let decided = backends(app).map_err(Msg::from).and_then(|b| {
        let probe = process::probe(pid)?;
        let catalog = app.state::<Packages>().catalog();
        Ok(auto::decide(&b, catalog.as_deref(), &probe, &process::Live(pid), state.started_without_anticheat(pid), crate::PRERELEASE_SHOWN))
    });
    let note = match decided {
        Err(e) => Some(not_on_after(e)),
        Ok(auto::Decision::Ignore) => return,
        Ok(auto::Decision::AlreadyLoaded) => None,
        // The player is at Headstart's old mod dialog, not in the game: the game's row says why.
        Ok(auto::Decision::Refuse(why) | auto::Decision::Tell(why, _)) => Some(why),
        // What the removal left behind (a shim it could not put the original back for) still
        // keeps Headstart out.
        Ok(auto::Decision::Enable(dll)) => match refusal(exe) {
            Some(why) => Some(msg!("oldmod.rust.left_alone", why = why)),
            None => match load_backend(app, &dll, pid, Some((false, false))) {
                Ok(Load::On(_)) => Some(msg!("oldmod.rust.on")),
                // Turned on once its package is in or the player clicks OK on the online warning; the
                // note is on the game's page.
                Ok(Load::Waiting(_)) => {
                    app.state::<Watch>().restarted.lock().retain(|(e, _)| e != exe);
                    return;
                }
                Err(e) => Some(not_on_after(e)),
            },
        },
    };
    state.auto_done.lock().insert(pid, note);
    app.state::<Watch>().restarted.lock().retain(|(e, _)| e != exe);
}

fn not_on_after(why: Msg) -> Msg {
    why.within(msg!("oldmod.rust.not_on_unsaid"), |why| msg!("oldmod.rust.not_on", why = why))
}

pub fn start(app: &AppHandle) -> std::io::Result<()> {
    app.manage(Watch::default());
    let handle = app.clone();
    std::thread::Builder::new().name("old-mods".into()).spawn(move || loop {
        std::thread::sleep(LOOK_EVERY);
        step(&handle);
    })?;
    Ok(())
}

/// Why an uninstall stopped, for the dialog.
#[derive(Debug, Serialize)]
pub struct Failure {
    /// "close", "remove" or "start": the step that did not happen.
    pub step: &'static str,
    /// The game is still running after it was asked to close; the dialog may offer to end it.
    pub still_running: bool,
    pub reason: Reason,
    pub message: Msg,
}

/// Why the game did not close.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Reason {
    /// It has no window to ask.
    NoWindow,
    /// It was asked, and is still open.
    StillOpen,
    /// Something else went wrong.
    Other,
}

#[derive(Debug, Serialize)]
pub struct Uninstalled {
    /// Where every removed file was kept, and the log of what was done.
    pub kept: PathBuf,
    pub log: PathBuf,
    pub files: usize,
    /// How the game was started again.
    pub started: Msg,
}

fn fail(step: &'static str, message: impl Into<Msg>) -> Failure {
    Failure { step, still_running: false, reason: Reason::Other, message: message.into() }
}

/// How the game in `offer` is started again: as Play started it, as Play would where Play
/// starts this very executable around its launcher (`[game.direct_start]`), through Steam
/// where the running copy is a Steam install, else from its executable with the command line
/// it had.
enum Again {
    Play(Start),
    Exe { exe: PathBuf, args: Vec<String> },
}

fn how_again(app: &AppHandle, offer: &Offer, by_play: bool) -> Result<Again, Msg> {
    let game = catalog_game(app, &offer.game_key)?;
    let vr = app.state::<App>().settings_with(|f| f.vr())?;
    if by_play {
        let start = store_installs(app)?.launches.remove(&offer.game_key).ok_or_else(|| format!("{} is no longer installed where Play started it from", offer.game_name))?;
        return Ok(Again::Play(crate::launch::for_headset(&game, start, true, vr)));
    }
    if game.direct_start.is_some() {
        if let Some(Start::Direct { start, store }) = store_installs(app)?.launches.remove(&offer.game_key) {
            if start.exe.to_string_lossy().to_lowercase() == offer.exe.to_string_lossy().to_lowercase() {
                return Ok(Again::Play(Start::Direct { start, store }));
            }
        }
    }
    if let Some(id) = stores::steam_app_id(&offer.exe)? {
        let start = Start::Store(stores::Launch { store: stores::Store::Steam, file: format!("steam://rungameid/{}", id.id), args: None, root: None });
        return Ok(Again::Play(crate::launch::for_headset(&game, start, game.stores.steam == Some(id.id), vr)));
    }
    Ok(Again::Exe { exe: offer.exe.clone(), args: offer.args.iter().skip(1).cloned().collect() })
}

fn start_again(app: &AppHandle, game: &str, again: Again) -> Result<Msg, Msg> {
    match again {
        Again::Play(Start::Store(l)) => {
            stores::launch(&l)?;
            Ok(msg!("oldmod.rust.started.store", game = game, store = l.store.label()))
        }
        Again::Play(Start::Direct { start, store }) => {
            let anticheat = start.anticheat;
            start_direct(app, start)?;
            Ok(match anticheat {
                Some(ac) => msg!("oldmod.rust.started.without_anticheat", game = game, store = store, anticheat = ac),
                None => msg!("oldmod.rust.started.without_launcher", game = game, store = store),
            })
        }
        Again::Exe { exe, args } => {
            let dir = exe.parent().expect("an executable is in a folder");
            std::process::Command::new(&exe).args(&args).current_dir(dir).spawn().map_err(|e| format!("starting {}: {e}", exe.display()))?;
            Ok(msg!("oldmod.rust.started.exe", game = game, exe = exe.display().to_string()))
        }
    }
}

/// Whether the process an offer was kept for is still the program at `kept`, from what its
/// id runs `now`. A process that has gone gives no path, and its offer still stands.
fn still_runs<E>(kept: &Path, now: Result<PathBuf, E>) -> bool {
    now.map_or(true, |exe| exe == kept)
}

/// The offer standing for the old mod in `game_key`, in the game in `pid`: the one kept for that
/// process, or what a fresh look at it finds.
fn offer_in(app: &AppHandle, watch: &Watch, game_key: &str, pid: u32) -> Result<Offer, Failure> {
    let open = watch.offers.lock().get(&pid).filter(|o| o.game_key == game_key).cloned();
    // An offer is kept by process id, and the id may since have gone to another program. A
    // process that has gone gives no path, and its offer still stands.
    if let Some(o) = open.filter(|o| still_runs(&o.exe, process::exe_path(pid))) {
        return Ok(o);
    }
    let exe = process::exe_path(pid).map_err(|e| fail("close", e.to_string()))?;
    match look_at(app, pid, &exe).map_err(|e| fail("remove", e))? {
        Look::Mod(o) if o.game_key == game_key => Ok(o),
        _ => Err(fail("remove", msg!("oldmod.rust.none", game = game_key))),
    }
}

/// Ends the game in `pid` (`end_it`) or asks it to close, and waits up to `CLOSE_WAIT` for it to go.
fn close_game(pid: u32, game_name: &str, end_it: bool) -> Result<(), Failure> {
    if end_it {
        process::terminate(pid).map_err(|e| fail("close", msg!("oldmod.rust.not_ended", game = game_name).because(e)))?;
    } else {
        let asked = process::request_close(pid).map_err(|e| fail("close", msg!("oldmod.rust.not_asked", game = game_name).because(e)))?;
        if asked == 0 {
            return Err(Failure {
                step: "close",
                still_running: true,
                reason: Reason::NoWindow,
                message: msg!("oldmod.rust.no_window", game = game_name),
            });
        }
    }
    let closed = process::wait_exit(pid, CLOSE_WAIT).map_err(|e| fail("close", e.to_string()))?;
    if !closed {
        return Err(Failure {
            step: "close",
            still_running: true,
            reason: Reason::StillOpen,
            message: msg!("oldmod.rust.still_open", game = game_name, seconds = CLOSE_WAIT.as_secs().to_string()),
        });
    }
    Ok(())
}

/// Takes `found`, the old mod `offer` stands for, out of its closed game, keeping what it
/// moves in `keep`. Refused while another process runs from the game's folder or the mod's.
fn take_out(offer: &Offer, found: &Found, keep: &Path) -> Result<Done, Failure> {
    // Another process from the game folder (a launcher, a crash reporter, a second
    // copy) may hold the mod's files or write them back.
    // The mod may sit outside the game folder (Outer Wilds' in OWML's Mods), so both are looked at.
    let game_dir = offer.exe.parent().expect("an executable is in a folder");
    let mut others = process::running_in(game_dir).map_err(|e| fail("remove", e.to_string()))?;
    if !found.root.starts_with(game_dir) {
        others.extend(process::running_in(&found.root).map_err(|e| fail("remove", e.to_string()))?);
    }
    if !others.is_empty() {
        let names: Vec<String> = others.iter().map(|(pid, exe)| format!("{} ({pid})", exe.display())).collect();
        return Err(fail("remove", msg!("oldmod.rust.still_runs", game = &offer.game_name, program = names.join(", "))));
    }
    oldmods::uninstall(found, keep, SystemTime::now()).map_err(|e| {
        fail("remove", msg!("oldmod.rust.not_removed", log = keep.join("removed.log").display().to_string()).because(e))
    })
}

fn uninstall_blocking(app: &AppHandle, game_key: &str, pid: u32, end_it: bool) -> Result<Uninstalled, Failure> {
    let watch = app.state::<Watch>();
    let _one = watch.busy.try_lock().ok_or_else(|| fail("close", msg!("oldmod.rust.busy")))?;
    // Read before the game is closed: without settings it could not be started again.
    app.state::<App>().ready().map_err(|e| fail("close", e))?;
    let offer = offer_in(app, &watch, game_key, pid)?;
    if let Some(why) = &offer.cannot_remove {
        return Err(fail("remove", why.clone()));
    }
    let by_play = app.state::<App>().launched.lock().contains_key(&pid);
    let again = how_again(app, &offer, by_play).map_err(|e| fail("start", e.within(msg!("oldmod.rust.no_start_unsaid", game = &offer.game_name), |why| msg!("oldmod.rust.no_start", game = &offer.game_name, why = why))))?;

    close_game(pid, &offer.game_name, end_it)?;
    watch.offers.lock().remove(&pid);
    app.state::<App>().launched.lock().remove(&pid);

    let keep = keep_dir().map_err(|e| fail("remove", e))?;
    let found: Option<Found> = oldmods::find(&offer.exe, &lopari_receipts().map_err(|e| fail("remove", e))?).map_err(|e| fail("remove", e.to_string()))?;
    let done = match found {
        Some(found) => Some(take_out(&offer, &found, &keep)?),
        None => None,
    };
    // The mod is out, so a keep for it has nothing left to keep.
    let kept = app.state::<App>().settings_with(|f| f.keeps_old_mod(&offer.game_key)).map_err(|e| fail("remove", msg!("oldmod.rust.settings_unread").because(e)))?;
    if kept {
        app.state::<App>()
            .change_settings(&Edit::Reset { key: Key::KeepOldMod { game: offer.game_key.clone() } })
            .map_err(|e| fail("remove", msg!("oldmod.rust.settings_unwritten").because(e.message)))?;
    }
    watch.restarted.lock().push((offer.exe.clone(), Instant::now()));
    let started = start_again(app, &offer.game_name, again).map_err(|e| {
        fail("start", e.within(msg!("oldmod.rust.not_started_unsaid", game = &offer.game_name), |why| msg!("oldmod.rust.not_started", game = &offer.game_name, why = why)))
    })?;
    Ok(match done {
        Some(d) => Uninstalled { kept: d.kept, log: d.log, files: d.files, started },
        None => Uninstalled { kept: keep.clone(), log: keep.join("removed.log"), files: 0, started },
    })
}

/// Takes the old mod out of the game in `pid`: asks the game to close (or ends it at once
/// when `end_it`, which the dialog sends only after the player said so), removes the mod,
/// and starts the game again.
#[tauri::command]
pub async fn oldmod_uninstall(app: AppHandle, game_key: String, pid: u32, end_it: bool) -> Result<Uninstalled, Failure> {
    tauri::async_runtime::spawn_blocking(move || uninstall_blocking(&app, &game_key, pid, end_it))
        .await
        .map_err(|e| fail("close", e.to_string()))?
}

/// Keeps the game's old mod: settings.toml remembers it and Headstart does not ask again.
#[tauri::command]
pub async fn oldmod_keep(app: AppHandle, game_key: String) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        app.state::<App>().change_settings(&Edit::Set { setting: Setting::KeepOldMod(game_key.clone()) }).map_err(|e| e.message)?;
        app.state::<Watch>().offers.lock().retain(|_, o| o.game_key != game_key);
        Ok(())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The old mod installed in the game in `pid`, kept or not, for its page. Once the game has ended
/// (`games::unless_ended`), the offer kept for it, which still stands (`still_runs`), rather than the
/// failed read.
#[tauri::command]
pub async fn oldmod_check(app: AppHandle, pid: u32) -> Result<Option<Offer>, String> {
    let kept = app.clone();
    let read = tauri::async_runtime::spawn_blocking(move || {
        let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
        Ok(match look_at(&app, pid, &exe)? {
            Look::Mod(o) => Some(o),
            Look::Unprofiled | Look::Clean => None,
        })
    })
    .await
    .map_err(|e| e.to_string())?;
    match crate::games::unless_ended(pid, read).await? {
        Some(offer) => Ok(offer),
        None => Ok(kept.state::<Watch>().offers.lock().get(&pid).cloned()),
    }
}

/// The offers still open, for a page that was not listening when they were made.
#[tauri::command]
pub fn oldmod_offers(watch: State<'_, Watch>) -> Vec<Offer> {
    watch.offers.lock().values().cloned().collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_offer_stands_for_its_own_game_or_a_closed_one_and_not_for_another_program() {
        let game = Path::new(r"D:\Games\X\x.exe");
        assert!(still_runs(game, Ok::<_, String>(game.to_path_buf())));
        assert!(still_runs(game, Err::<PathBuf, _>("process 7 is not running")));
        assert!(!still_runs(game, Ok::<_, String>(PathBuf::from(r"C:\Windows\notepad.exe"))));
    }
}
