// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! 3D in a VR headset (headstart_headset). While 3D is on for a headset and a game has head
//! tracking on, HeadStart looks for SteamVR and puts the game's picture on a screen in the
//! headset. The headset is then player one's tracker: its poses go to HeadStart's own tracker
//! port, as the webcam's do, and the webcam stops for it as it stops for any other tracker.

use std::net::{Ipv4Addr, SocketAddr};
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::Arc;

use headstart_core::process;
use headstart_headset::screen::State as Screen;
use headstart_headset::{vrpath, Headset};
use serde::Serialize;
use tauri::{AppHandle, Manager};

use crate::stereo::Output;
use crate::{applog, relays, webcam, App};

#[derive(Default)]
pub struct Slot {
    running: Option<Headset>,
    /// Why the last start failed, until one does not.
    failed: Option<String>,
    /// The headset is player one's tracker, as last decided.
    tracking: bool,
    /// The headset has been centred by itself since SteamVR started.
    centred: Arc<AtomicBool>,
}

impl Slot {
    pub fn tracking(&self) -> bool {
        self.tracking
    }

    /// A game's picture is on the screen in the headset.
    pub fn shows_a_game(&self) -> bool {
        self.running.as_ref().is_some_and(|h| matches!(h.state(), Screen::Showing(_)))
    }

    /// Makes where the headset is now the centre (the recenter key).
    pub fn recenter(&self) {
        if let Some(h) = &self.running {
            h.recenter();
        }
    }
}

#[derive(Debug, PartialEq)]
struct Wanted {
    target: SocketAddr,
    games: Vec<u32>,
}

/// None while nothing is to be shown in a headset.
fn wanted(state: &App) -> Option<Wanted> {
    let stereo = state.settings_with(|f| f.stereo()).ok()?;
    if !cfg!(windows) || !stereo.enabled || stereo.output != Output::Steamvr || relays::updating() {
        return None;
    }
    let games: Vec<u32> = state.relays.lock().keys().copied().collect();
    let port = state.tracker.lock().port;
    (!games.is_empty()).then(|| Wanted { target: (Ipv4Addr::LOCALHOST, port).into(), games })
}

/// The headset is to be player one's tracker: a game is on its screen, the player has it
/// followed, and the tracker port is open for its poses.
pub fn claims(state: &App) -> bool {
    state.settings_with(|f| f.headset_tracking()).unwrap_or(false) && state.headset.lock().shows_a_game() && state.tracker.lock().receivers[0].is_some()
}

/// One look, from the auto thread: after Auto webcam's, which stops a webcam the headset takes
/// over from.
pub fn step(state: &App) {
    step_with(state, start);
}

fn step_with(state: &App, start: impl FnOnce(&Wanted, Arc<AtomicBool>) -> Result<Headset, String>) {
    let wanted = wanted(state);
    let unwanted = {
        let mut slot = state.headset.lock();
        match &slot.running {
            Some(h) if wanted.as_ref().is_none_or(|w| w.target != h.target()) => slot.running.take(),
            _ => None,
        }
    };
    if let Some(h) = unwanted {
        ended(state, h);
    }
    if let Some(wanted) = wanted {
        let mut slot = state.headset.lock();
        match &slot.running {
            Some(h) => h.games(wanted.games),
            None => match start(&wanted, slot.centred.clone()) {
                Ok(h) => {
                    state.shaping.headset_started(h.source());
                    slot.running = Some(h);
                    slot.failed = None;
                }
                Err(e) => {
                    applog::line_when_changed("headset", &format!("headset: could not start: {e}"));
                    slot.failed = Some(e);
                }
            },
        }
    }
    let (tracks, changed) = {
        let _one = webcam::STARTING.lock();
        let tracks = claims(state) && !webcam_feeds_player_one(state);
        (tracks, follow(state, tracks))
    };
    if changed {
        state.reconcile();
        applog::line(if tracks { "the headset is player one's head tracker" } else { "the headset stopped being player one's head tracker" });
    }
}

/// Whether this changed who tracks player one.
fn follow(state: &App, tracks: bool) -> bool {
    let mut slot = state.headset.lock();
    if let Some(h) = &slot.running {
        h.follow(tracks);
    }
    std::mem::replace(&mut slot.tracking, tracks) != tracks
}

/// Has the headset send nothing until the next look: a webcam is about to feed player one. The
/// caller holds the webcam's STARTING.
pub fn make_way(state: &App) {
    follow(state, false);
}

fn webcam_feeds_player_one(state: &App) -> bool {
    let port = state.tracker.lock().port;
    state.webcam.lock().as_ref().is_some_and(|r| r.running() && r.player(port) == Some(1))
}

/// Takes the screen down and leaves SteamVR.
pub fn end(state: &App) {
    let running = {
        let mut slot = state.headset.lock();
        slot.tracking = false;
        slot.running.take()
    };
    if let Some(h) = running {
        ended(state, h);
    }
}

fn ended(state: &App, headset: Headset) {
    let source = headset.source();
    // Joins its thread, so with no lock of App's held.
    drop(headset);
    state.shaping.headset_ended(source);
}

fn registry() -> Result<PathBuf, String> {
    Ok(vrpath::file_in(&dirs::data_local_dir().ok_or("Windows names no local app data folder")?))
}

#[cfg(windows)]
fn start(wanted: &Wanted, centred: Arc<AtomicBool>) -> Result<Headset, String> {
    use headstart_headset::{picture::Mapped, steamvr::Installed};
    let steamvr = Installed { registry: registry()? };
    Headset::start(steamvr, Mapped::default(), wanted.target, wanted.games.clone(), centred, Box::new(applog::line)).map_err(|e| e.to_string())
}

#[cfg(not(windows))]
fn start(_: &Wanted, _: Arc<AtomicBool>) -> Result<Headset, String> {
    unreachable!("a headset is wanted on Windows alone")
}

/// What the 3D settings say of the headset.
#[derive(Debug, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum HeadsetView {
    /// Games are not shown in a headset on this system.
    WindowsOnly,
    /// The 3D switch is off.
    Off,
    NotInstalled,
    NotRunning,
    Waiting,
    Showing { pid: u32 },
    /// `reason` is SteamVR's own, or Windows'.
    Failed { reason: String },
}

impl From<Screen> for HeadsetView {
    fn from(screen: Screen) -> HeadsetView {
        match screen {
            Screen::NotInstalled => HeadsetView::NotInstalled,
            Screen::NotRunning => HeadsetView::NotRunning,
            Screen::Waiting => HeadsetView::Waiting,
            Screen::Showing(pid) => HeadsetView::Showing { pid },
            Screen::Failed(reason) => HeadsetView::Failed { reason },
        }
    }
}

fn view(state: &App, registry: impl FnOnce() -> Result<PathBuf, String>) -> Result<HeadsetView, String> {
    let on = state.settings_with(|f| f.stereo().enabled)?;
    if !cfg!(windows) {
        return Ok(HeadsetView::WindowsOnly);
    }
    if !on {
        return Ok(HeadsetView::Off);
    }
    let slot = state.headset.lock();
    if let Some(h) = &slot.running {
        return Ok(h.state().into());
    }
    if let Some(reason) = slot.failed.clone() {
        return Ok(HeadsetView::Failed { reason });
    }
    drop(slot);
    before_a_game(&registry()?)
}

/// With no game on, SteamVR is only looked for, on the disk and among the running programs.
fn before_a_game(registry: &Path) -> Result<HeadsetView, String> {
    match vrpath::runtime(registry) {
        Err(reason) => Ok(HeadsetView::Failed { reason }),
        Ok(None) => Ok(HeadsetView::NotInstalled),
        Ok(Some(_)) => {
            let programs = process::list_all().map_err(|e| e.to_string())?;
            let runs = programs.iter().any(|(_, name)| name.eq_ignore_ascii_case("vrserver.exe"));
            Ok(if runs { HeadsetView::Waiting } else { HeadsetView::NotRunning })
        }
    }
}

#[tauri::command]
pub async fn headset_state(app: AppHandle) -> Result<HeadsetView, String> {
    tauri::async_runtime::spawn_blocking(move || view(&app.state::<App>(), registry)).await.map_err(|e| e.to_string())?
}

#[cfg(all(test, windows))]
mod tests {
    use std::sync::atomic::Ordering;
    use std::time::{Duration, Instant};

    use headstart_headset::testing::{Playing, Running, Seen};

    use super::*;
    use crate::relays::Relay;
    use crate::settings::{Edit, Key, Setting};
    use crate::testing::{auto_app, free_ports};

    const GAME: u32 = 77;

    fn set(app: &App, setting: Setting) {
        app.change_settings(&Edit::Set { setting }).unwrap();
    }

    /// 3D on for a headset, with a game on.
    fn playing() -> App {
        let app = auto_app();
        set(&app, Setting::StereoOutput(Output::Steamvr));
        set(&app, Setting::StereoEnabled(true));
        turn_on(&app);
        app
    }

    fn turn_on(app: &App) {
        let port = free_ports();
        let file = std::env::temp_dir().join(format!("headstart-headset-{}-{port}.ini", std::process::id()));
        app.relays.lock().insert(GAME, Relay { port, file, smoothing: Some(app.backend_smoothing().unwrap()) });
        app.reconcile();
    }

    fn until(what: &str, mut done: impl FnMut() -> bool) {
        let end = Instant::now() + Duration::from_secs(10);
        while !done() {
            assert!(Instant::now() < end, "waited ten seconds until {what}");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    /// One look at a SteamVR that runs, which starts at most once.
    fn look(app: &App, seen: &Arc<Seen>) {
        step_with(app, |w, centred| Headset::start(Running(seen.clone()), Playing::default(), w.target, w.games.clone(), centred, Box::new(|_| {})).map_err(|e| e.to_string()));
    }

    fn until_shown(app: &App) {
        until("the game is on the screen", || app.headset.lock().shows_a_game());
    }

    fn joined(seen: &Seen) -> bool {
        seen.joined.load(Ordering::SeqCst)
    }

    #[test]
    fn steamvr_is_looked_for_only_with_3d_on_for_a_headset_and_a_game_on() {
        let app = auto_app();
        let nothing = |app: &App| step_with(app, |w, _| panic!("looked for SteamVR: {w:?}"));
        turn_on(&app);
        nothing(&app);
        set(&app, Setting::StereoEnabled(true));
        nothing(&app);
        set(&app, Setting::StereoOutput(Output::Steamvr));
        assert_eq!(wanted(&app).map(|w| w.games), Some(vec![GAME]));
        app.relays.lock().clear();
        nothing(&app);
    }

    #[test]
    fn a_headset_with_a_game_on_its_screen_is_player_one_s_tracker_until_3d_goes_off() {
        let app = playing();
        set(&app, Setting::TrackerSmoothingPlayer { player: 1, on: true });
        let seen = Arc::new(Seen::default());
        assert_eq!(app.backend_smoothing().unwrap().players, [1]);
        look(&app, &seen);
        until_shown(&app);
        look(&app, &seen);
        assert!(app.headset.lock().tracking());
        assert!(app.backend_smoothing().unwrap().players.is_empty(), "the games smooth no headset");
        until("a pose reaches the tracker port", || app.tracker.lock().receivers[0].as_ref().unwrap().latest().is_some_and(|(p, _)| (p.yaw - 90.0).abs() < 1e-3));
        assert_eq!(view(&app, || panic!("a game is on")), Ok(HeadsetView::Showing { pid: GAME }));

        let centred = seen.recenters.load(Ordering::SeqCst);
        app.headset.lock().recenter();
        until("the key recenters the headset", || seen.recenters.load(Ordering::SeqCst) == centred + 1);

        set(&app, Setting::StereoEnabled(false));
        look(&app, &seen);
        assert!(!joined(&seen) && !app.headset.lock().tracking());
        assert_eq!(app.backend_smoothing().unwrap().players, [1]);
        assert_eq!(view(&app, || panic!("3D is off")), Ok(HeadsetView::Off));
    }

    #[test]
    fn a_headset_that_is_not_followed_only_shows_the_game() {
        let app = playing();
        set(&app, Setting::StereoHeadsetTracking(false));
        let seen = Arc::new(Seen::default());
        look(&app, &seen);
        until_shown(&app);
        look(&app, &seen);
        assert!(!claims(&app) && !app.headset.lock().tracking());
        std::thread::sleep(Duration::from_millis(100));
        assert!(app.tracker.lock().receivers[0].as_ref().unwrap().latest().is_none());
        app.change_settings(&Edit::Reset { key: Key::StereoHeadsetTracking }).unwrap();
        look(&app, &seen);
        assert!(app.headset.lock().tracking());
    }

    #[test]
    fn the_headset_sends_nothing_while_a_webcam_is_about_to() {
        let app = playing();
        let seen = Arc::new(Seen::default());
        look(&app, &seen);
        until_shown(&app);
        look(&app, &seen);
        make_way(&app);
        assert!(claims(&app) && !app.headset.lock().tracking(), "it asks for the port and does not use it");
        std::thread::sleep(Duration::from_millis(50));
        let sent = || app.tracker.lock().receivers[0].as_ref().unwrap().state().packets;
        let before = sent();
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(sent(), before);
    }

    #[test]
    fn a_new_tracker_port_and_exit_each_leave_steamvr() {
        let app = playing();
        let seen = Arc::new(Seen::default());
        look(&app, &seen);
        until_shown(&app);
        let first = app.headset.lock().running.as_ref().unwrap().target();
        let port = free_ports();
        app.reopen(|t| t.port = port);
        look(&app, &seen);
        until_shown(&app);
        let second = app.headset.lock().running.as_ref().unwrap().target();
        assert_eq!((first.port() == port, second.port()), (false, port));
        assert!(joined(&seen));
        end(&app);
        assert!(!joined(&seen));
    }

    #[test]
    fn with_no_game_on_the_settings_say_whether_steamvr_is_there() {
        let dir = std::env::temp_dir().join(format!("headstart-headset-registry-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        assert_eq!(before_a_game(&dir.join("missing.vrpath")), Ok(HeadsetView::NotInstalled));
        let broken = dir.join("broken.vrpath");
        std::fs::write(&broken, "{").unwrap();
        assert!(matches!(before_a_game(&broken), Ok(HeadsetView::Failed { reason }) if reason.contains("broken.vrpath")));
        let kinds = [HeadsetView::NotRunning, HeadsetView::Showing { pid: 5 }, HeadsetView::Failed { reason: "why".into() }].map(|v| serde_json::to_string(&v).unwrap());
        assert_eq!(kinds, [r#"{"kind":"not_running"}"#, r#"{"kind":"showing","pid":5}"#, r#"{"kind":"failed","reason":"why"}"#]);
    }
}
