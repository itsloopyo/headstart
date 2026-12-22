// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's window in front of a game, for what the player must read before playing on: the
//! warning before a load into a game that may ban players online (`online`), and why Auto inject
//! left a game alone where the player can do something about it (`auto`), the offer to set up a
//! game that loads HeadStart's plugin itself, or to restart it with the plugin in (`plugin_games`), and that a game runs
//! its Linux build, which Headstart cannot load into (`linux_build`). Owner, 2026-12-09: a
//! player with a full-screen game in front has to understand what is happening. The window is
//! Headstart's own page, so it looks like the rest of Headstart. It stands above other windows and
//! takes the focus from the game; where Windows keeps the game in front, the game is minimised
//! until the player answers, and the window says so. One shows at a time; the rest wait their turn.

use std::collections::VecDeque;
use std::sync::mpsc;

use headstart_core::locale::Msg;
use headstart_core::process;
use parking_lot::MutexGuard;
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager, WebviewUrl, WebviewWindow, WebviewWindowBuilder};

use crate::settings::{Edit, Key, Setting};
use crate::{applog, language, plugin_games, App};

pub const LABEL: &str = "alert";
const CHANGED: &str = "alert-changed";
const WIDTH: f64 = 520.0;
/// The window's height until the page has measured what it shows.
const FIRST_HEIGHT: f64 = 380.0;

/// What the window says.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Said {
    /// `[game] online_warning` or `online_mode`, a paragraph each. OK turns the game on; Cancel leaves this run alone.
    Online { paragraphs: Vec<Msg> },
    /// Auto inject left a game with `anticheat` (PunkBuster) alone. The window's Turn on loads
    /// Headstart into process `pid`, once the player has read the warning.
    Manual { pid: u32, anticheat: String },
    /// Auto inject left alone a game it turns on only when Headstart's Play started it.
    OnlyPlay,
    /// The game loads HeadStart's plugin itself, and the player has not set it up (`plugin_games`).
    /// The window sets up the game `key`.
    SetUp { key: String },
    /// A game that loads HeadStart's plugin itself, and is set up, was started some other way than
    /// with Play. The window's Restart closes it and starts it as Play does (`plugin_games`).
    Restart,
    /// The game runs its own Linux build, which Headstart cannot load into (`linux_build`).
    #[cfg(not(windows))]
    LinuxBuild,
}

/// The alert the window shows.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Shown {
    id: u64,
    game: String,
    said: Said,
    /// The player may turn this message off for the game.
    quiet: bool,
    /// Windows kept the game in front of the window, so Headstart minimised it until the answer.
    minimised: bool,
}

struct Pending {
    id: u64,
    game: String,
    said: Said,
    game_pid: u32,
    /// When the game's process started, which tells it from a later process given its id.
    game_started: u64,
    /// The game's key, for "Don't tell me again"; None where the message cannot be turned off.
    quiet_key: Option<String>,
    /// The game's window, minimised to let the alert in front.
    minimised: Option<isize>,
    /// Who waits for the answer: true for the button that goes ahead.
    reply: Option<Reply>,
}

/// Where an alert's answer goes.
enum Reply {
    /// `ask`'s thread, which waits until it comes.
    Awaited(mpsc::Sender<bool>),
    /// `tell_heard`'s hearer, which may have let go once the game's processes have all closed.
    Heard(mpsc::Sender<bool>),
}

/// The alerts waiting, the one shown first.
#[derive(Default)]
pub struct Alerts {
    next: u64,
    queue: VecDeque<Pending>,
    /// The window is up, showing the first alert.
    open: bool,
}

impl Alerts {
    /// Queues an alert and gives its id, and whether the window has to come up for it.
    fn push(&mut self, game: &str, said: Said, (game_pid, game_started): (u32, u64), quiet_key: Option<String>, reply: Option<Reply>) -> (u64, bool) {
        self.next += 1;
        let id = self.next;
        self.queue.push_back(Pending { id, game: game.to_string(), said, game_pid, game_started, quiet_key, minimised: None, reply });
        let opens = !self.open;
        self.open = true;
        (id, opens)
    }

    fn shown(&self) -> Option<Shown> {
        self.queue.front().map(|p| Shown {
            id: p.id,
            game: p.game.clone(),
            said: p.said.clone(),
            quiet: p.quiet_key.is_some(),
            minimised: p.minimised.is_some(),
        })
    }

    /// Takes the shown alert, if it is `id`.
    fn take(&mut self, id: u64) -> Option<Pending> {
        if self.queue.front().is_some_and(|p| p.id == id) {
            self.queue.pop_front()
        } else {
            None
        }
    }

    /// Notes the game window minimised for alert `id`; false when the alert is already answered.
    #[cfg_attr(not(windows), allow(dead_code, reason = "only Windows minimises the game"))]
    fn minimised(&mut self, id: u64, window: isize) -> bool {
        match self.queue.iter_mut().find(|p| p.id == id) {
            Some(p) => {
                p.minimised = Some(window);
                true
            }
            None => false,
        }
    }
}

/// Shows `said` about `game` in front of the game in process `game_pid` and waits for the
/// player: true for the button that goes ahead. Blocks, so it runs on a thread of its own.
pub fn ask(app: &AppHandle, game: &str, said: Said, game_pid: u32) -> Result<bool, String> {
    let (tx, rx) = mpsc::channel();
    add(app, game, said, game_pid, None, Some(Reply::Awaited(tx)))?;
    rx.recv().map_err(|_| format!("the window about {game} closed without an answer"))
}

/// Shows `said` about `game` in front of the game in process `game_pid` and returns. `key` is the
/// game's key, under which the player can turn the message off.
pub fn tell(app: &AppHandle, game: &str, said: Said, game_pid: u32, key: String) -> Result<(), String> {
    add(app, game, said, game_pid, Some(key), None)
}

/// As `tell`, and hands back where the answer comes: the player's answer (true for the button
/// that goes ahead), or a close without one when the alert is dropped, as it is when the game's
/// process closes first.
pub fn tell_heard(app: &AppHandle, game: &str, said: Said, game_pid: u32, key: String) -> Result<mpsc::Receiver<bool>, String> {
    let (tx, rx) = mpsc::channel();
    add(app, game, said, game_pid, Some(key), Some(Reply::Heard(tx)))?;
    Ok(rx)
}

fn add(app: &AppHandle, game: &str, said: Said, game_pid: u32, quiet_key: Option<String>, reply: Option<Reply>) -> Result<(), String> {
    let game_started = process::started(game_pid).map_err(|e| format!("reading when {game} started: {e}"))?;
    let state = app.state::<App>();
    // Held while the window comes up, so an answer to the alert before it cannot hide it meanwhile.
    let mut alerts = state.alerts.lock();
    let (id, opens) = alerts.push(game, said, (game_pid, game_started), quiet_key, reply);
    if !opens {
        applog::line(&format!("alert: the window about {game} waits for the one before it"));
        return Ok(());
    }
    if let Err(e) = bring_up(app, &mut alerts, id, game_pid) {
        // The window was down, so this alert is the only one queued.
        alerts.queue.clear();
        close(app, &mut alerts);
        return Err(e);
    }
    Ok(())
}

/// Shows the first alert queued, or hides the window when there is none. An alert the window
/// cannot be brought up for is dropped, and its asker told so.
fn show_first(app: &AppHandle, alerts: &mut MutexGuard<'_, Alerts>) {
    while let Some((id, game_pid)) = alerts.queue.front().map(|p| (p.id, p.game_pid)) {
        match bring_up(app, alerts, id, game_pid) {
            Ok(()) => return,
            Err(e) => {
                let dropped = alerts.queue.pop_front().expect("the alert just tried");
                applog::line(&format!("alert: the window about {} could not be brought up, so it is dropped: {e}", dropped.game));
            }
        }
    }
    close(app, alerts);
}

/// Hides the window, with no alert left to show.
fn close(app: &AppHandle, alerts: &mut MutexGuard<'_, Alerts>) {
    alerts.open = false;
    if let Some(window) = app.get_webview_window(LABEL) {
        if let Err(e) = window.hide() {
            applog::line(&format!("alert: the window with nothing left to show could not be hidden: {e}"));
        }
    }
}

/// Drops the alerts about games that have closed, telling their askers so, and shows the next.
/// Called from Auto inject's loop, once a second.
pub fn forget_closed(app: &AppHandle) {
    let state = app.state::<App>();
    let mut alerts = state.alerts.lock();
    let front = alerts.queue.front().map(|p| p.id);
    let before = alerts.queue.len();
    alerts.queue.retain(|p| match process::started(p.game_pid) {
        Ok(s) if s == p.game_started => true,
        Ok(_) => {
            applog::line(&format!("alert: {} closed, so the window about it is dropped", p.game));
            false
        }
        Err(e) => {
            applog::line(&format!("alert: {}'s process could not be read, so the window about it is dropped: {e}", p.game));
            false
        }
    });
    if alerts.queue.len() == before {
        return;
    }
    if alerts.queue.front().map(|p| p.id) != front {
        show_first(app, &mut alerts);
    }
}

/// Shows the window for the first alert, which is `id`, and brings it in front of the game.
fn bring_up(app: &AppHandle, alerts: &mut MutexGuard<'_, Alerts>, id: u64, game_pid: u32) -> Result<(), String> {
    let window = match app.get_webview_window(LABEL) {
        Some(w) => w,
        None => build(app)?,
    };
    let game = alerts.queue.front().map(|p| p.game.clone()).expect("the alert to bring up is queued");
    window.set_title(&format!("HeadStart: {game}")).map_err(|e| format!("naming the window: {e}"))?;
    app.emit_to(LABEL, CHANGED, ()).map_err(|e| format!("telling the window what to show: {e}"))?;
    window.show().map_err(|e| format!("showing the window: {e}"))?;
    applog::line(&format!("alert: the window about {game} is up"));
    front(app, &window, id, game_pid, game)
}

fn build(app: &AppHandle) -> Result<WebviewWindow, String> {
    // WebView2 runs every window of a process in one browser, which takes one set of arguments.
    let args = app.config().app.windows.iter().find(|w| w.label == "main").and_then(|w| w.additional_browser_args.clone());
    let mut builder = WebviewWindowBuilder::new(app, LABEL, WebviewUrl::App("index.html".into()))
        .title("HeadStart")
        .inner_size(WIDTH, FIRST_HEIGHT)
        // GTK keeps a window the player cannot resize at its first size, so there `alert_fit` holds
        // it to the size of what it says.
        .resizable(cfg!(not(windows)))
        .maximizable(false)
        .minimizable(false)
        .decorations(false)
        .always_on_top(true)
        .focused(true)
        .center()
        .visible(false)
        // The palette's panel, so the window is never white before the page draws.
        .background_color(tauri::window::Color(0x1B, 0x20, 0x30, 0xFF));
    if let Some(args) = &args {
        builder = builder.additional_browser_args(args);
    }
    let window = builder.build().map_err(|e| format!("making HeadStart's window in front of the game: {e}"))?;
    #[cfg(windows)]
    crate::turn_off_browser_keys(&window).map_err(|e| format!("turning off the browser keys in the window in front of the game: {e}"))?;
    Ok(window)
}

/// Takes the foreground for the window from the game, on a thread of its own since it waits
/// for the game to minimise where it must.
#[cfg(windows)]
fn front(app: &AppHandle, window: &WebviewWindow, id: u64, game_pid: u32, game: String) -> Result<(), String> {
    let hwnd = window.hwnd().map_err(|e| format!("finding the window's handle: {e}"))?.0 as isize;
    let app = app.clone();
    std::thread::Builder::new()
        .name("alert-front".into())
        .spawn(move || match foreground::to_front(hwnd, game_pid) {
            foreground::Fronted::Front => applog::line(&format!("alert: the window about {game} came to the front")),
            foreground::Fronted::Behind(why) => applog::line(&format!("alert: the window about {game} is on top but could not take the focus: {why}")),
            foreground::Fronted::Minimised(game_window) => {
                applog::line(&format!("alert: Windows kept {game} in front of the window, so HeadStart minimised the game until the player answers"));
                let state = app.state::<App>();
                let mut alerts = state.alerts.lock();
                if !alerts.minimised(id, game_window) {
                    drop(alerts);
                    foreground::restore(game_window);
                } else if let Err(e) = app.emit_to(LABEL, CHANGED, ()) {
                    applog::line(&format!("alert: the window could not be told that {game} was minimised: {e}"));
                }
            }
        })
        .map(|_| ())
        .map_err(|e| format!("starting the thread that brings the window to the front: {e}"))
}

/// On Linux the window asks the window manager for the focus, which decides.
#[cfg(not(windows))]
fn front(_app: &AppHandle, window: &WebviewWindow, _id: u64, _game_pid: u32, _game: String) -> Result<(), String> {
    window.set_focus().map_err(|e| format!("asking for the focus: {e}"))
}

/// The player's answer to alert `id`: `accept` for the button that goes ahead, `quiet` for
/// "Don't tell me again" or "Remember my choice" ticked. The next alert shows, or the window goes.
fn answer(app: &AppHandle, id: u64, accept: bool, quiet: bool) -> Result<(), String> {
    let state = app.state::<App>();
    let mut alerts = state.alerts.lock();
    let shown = alerts.queue.front().filter(|p| p.id == id).ok_or_else(|| format!("message {id} was already answered"))?;
    if quiet {
        let key = shown.quiet_key.clone().ok_or_else(|| format!("the message about {} cannot be turned off", shown.game))?;
        // The box on this one keeps the answer, whichever it is.
        let restarts = accept && shown.said == Said::Restart;
        let (key, other) = if restarts { (plugin_games::restart_key(&key), key) } else { (key.clone(), plugin_games::restart_key(&key)) };
        state.change_settings(&Edit::Reset { key: Key::QuietGame { game: other } }).map_err(|e| e.message)?;
        state.change_settings(&Edit::Set { setting: Setting::QuietGame(key) }).map_err(|e| e.message)?;
        let kept = if restarts { "has it restarted with head tracking from now on" } else { "turned off the messages about it in front of the game" };
        applog::line(&format!("alert: about {}, the player {kept}", shown.game));
        app.emit("settings-changed", ()).map_err(|e| format!("telling HeadStart's window the settings changed: {e}"))?;
    }
    let done = alerts.take(id).expect("the shown alert is the one answered");
    applog::line(&format!("alert: the player answered the window about {} with {}", done.game, if accept { "the button that goes ahead" } else { "the one that does not" }));
    #[cfg(windows)]
    if let Some(game_window) = done.minimised {
        foreground::restore(game_window);
    }
    match done.reply {
        Some(Reply::Awaited(tx)) => tx.send(accept).expect("the thread that asked waits for the answer"),
        // The hearer lets go when its game has closed, and then has no use for the answer.
        Some(Reply::Heard(tx)) => {
            let _ = tx.send(accept);
        }
        None => {}
    }
    show_first(app, &mut alerts);
    Ok(())
}

/// The window's close (Alt+F4) answers with the button that does not go ahead.
pub fn closed(app: &AppHandle) {
    let app = app.clone();
    // The main thread, which this is called on, must not wait for the alerts' lock.
    let spawned = std::thread::Builder::new().name("alert-closed".into()).spawn(move || {
        let state = app.state::<App>();
        let id = state.alerts.lock().queue.front().map(|p| p.id);
        let Some(id) = id else {
            close(&app, &mut state.alerts.lock());
            return;
        };
        if let Err(e) = answer(&app, id, false, false) {
            applog::line(&format!("alert: closing the window did not answer it: {e}"));
        }
    });
    if let Err(e) = spawned {
        applog::line(&format!("alert: the window's close was not taken as an answer: {e}"));
    }
}

#[derive(Serialize)]
pub struct AlertView {
    language: String,
    shown: Option<Shown>,
}

#[tauri::command]
pub async fn alert_state(app: AppHandle) -> AlertView {
    let state = app.state::<App>();
    let chosen = state.settings_with(|f| f.language().map(str::to_string)).ok().flatten();
    let shown = state.alerts.lock().shown();
    AlertView { language: language::code(chosen.as_deref()), shown }
}

#[tauri::command]
pub async fn alert_answer(app: AppHandle, id: u64, accept: bool, quiet: bool) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || answer(&app, id, accept, quiet)).await.map_err(|e| e.to_string())?
}

/// Sizes the window to the `height` its page measured for alert `id`, no taller than the screen
/// it is on leaves room for, where the page scrolls, and centres it.
#[tauri::command]
pub async fn alert_fit(app: AppHandle, id: u64, height: f64) -> Result<(), String> {
    if app.state::<App>().alerts.lock().queue.front().is_none_or(|p| p.id != id) {
        return Ok(());
    }
    let window = app.get_webview_window(LABEL).ok_or("the window in front of the game is gone")?;
    let monitor = window.current_monitor().map_err(|e| e.to_string())?.ok_or("the window is on no screen")?;
    let room = f64::from(monitor.work_area().size.height) / monitor.scale_factor();
    let size = tauri::LogicalSize::new(WIDTH, height.min(room));
    #[cfg(not(windows))]
    {
        window.set_min_size(Some(size)).map_err(|e| e.to_string())?;
        window.set_max_size(Some(size)).map_err(|e| e.to_string())?;
    }
    window.set_size(size).map_err(|e| e.to_string())?;
    window.center().map_err(|e| e.to_string())
}

#[cfg(windows)]
mod foreground {
    use std::time::{Duration, Instant};

    use windows_sys::Win32::System::Threading::{AttachThreadInput, GetCurrentThreadId};
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        BringWindowToTop, GetForegroundWindow, GetWindowThreadProcessId, IsIconic, PeekMessageW, SetForegroundWindow, ShowWindowAsync, MSG, PM_NOREMOVE,
        SW_MINIMIZE, SW_RESTORE,
    };

    /// How long the game is given to minimise before the window is set in front again.
    const MINIMISE_FOR: Duration = Duration::from_secs(2);

    pub enum Fronted {
        Front,
        /// The game's window (its handle) was minimised to let the window in front.
        Minimised(isize),
        /// The window is up, on top, but another keeps the focus, and why.
        Behind(String),
    }

    /// Brings `window` to the front. Windows lets a program take the foreground only in a few
    /// cases, one being that its thread shares input with the window in front, so this thread
    /// attaches to that window's thread, sets the window in front and lets go. Where the game
    /// (process `game_pid`) still keeps the foreground, its window is minimised and the window set
    /// in front again; `restore` puts the game back once answered.
    pub fn to_front(window: isize, game_pid: u32) -> Fronted {
        let window = window as windows_sys::Win32::Foundation::HWND;
        // SAFETY: plain Win32 calls on window handles and thread ids; each fails without harm on one that has gone.
        unsafe {
            // AttachThreadInput needs both threads to have a message queue; peeking makes this one's.
            let mut msg: MSG = std::mem::zeroed();
            PeekMessageW(&mut msg, std::ptr::null_mut(), 0, 0, PM_NOREMOVE);
            let front = GetForegroundWindow();
            if front == window {
                return Fronted::Front;
            }
            let mut front_pid = 0u32;
            let front_thread = if front.is_null() { 0 } else { GetWindowThreadProcessId(front, &mut front_pid) };
            let me = GetCurrentThreadId();
            let attached = front_thread != 0 && front_thread != me && AttachThreadInput(me, front_thread, 1) != 0;
            BringWindowToTop(window);
            SetForegroundWindow(window);
            if attached {
                AttachThreadInput(me, front_thread, 0);
            }
            if GetForegroundWindow() == window {
                return Fronted::Front;
            }
            if front_pid != game_pid || front.is_null() {
                return Fronted::Behind(format!("process {front_pid} has the focus and is not the game"));
            }
            // Async: a game busy loading may not handle its messages for a while, and ShowWindow
            // would wait for it.
            ShowWindowAsync(front, SW_MINIMIZE);
            let minimising = Instant::now() + MINIMISE_FOR;
            while IsIconic(front) == 0 && Instant::now() < minimising {
                std::thread::sleep(Duration::from_millis(20));
            }
            SetForegroundWindow(window);
            if GetForegroundWindow() == window {
                Fronted::Minimised(front as isize)
            } else {
                ShowWindowAsync(front, SW_RESTORE);
                Fronted::Behind("Windows kept the game in front even with it minimised".into())
            }
        }
    }

    /// Puts back the game window `to_front` minimised.
    pub fn restore(window: isize) {
        let window = window as windows_sys::Win32::Foundation::HWND;
        // SAFETY: a window handle; ShowWindowAsync and SetForegroundWindow fail harmlessly on one that has closed.
        unsafe {
            ShowWindowAsync(window, SW_RESTORE);
            SetForegroundWindow(window);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_alert_shows_at_a_time_and_the_next_waits_its_turn() {
        let mut a = Alerts::default();
        let (first, opens) = a.push("F.E.A.R.", Said::OnlyPlay, (7, 1), Some("lithtech/F.E.A.R.".into()), None);
        assert!(opens);
        let (second, opens) = a.push("Sonic", Said::Online { paragraphs: vec![] }, (8, 1), None, None);
        assert!(!opens, "the window is already up");
        let shown = a.shown().unwrap();
        assert_eq!((shown.id, shown.game.as_str(), shown.quiet, shown.minimised), (first, "F.E.A.R.", true, false));
        assert!(a.take(second).is_none(), "only the shown alert is answered");
        assert!(a.minimised(second, 42), "a waiting alert keeps the game it minimised");
        assert_eq!(a.take(first).unwrap().game, "F.E.A.R.");
        let shown = a.shown().unwrap();
        assert_eq!((shown.id, shown.quiet, shown.minimised), (second, false, true));
        assert!(a.take(second).is_some());
        assert!(!a.minimised(second, 42), "an answered alert has no game to keep minimised");
        assert!(a.shown().is_none());
    }
}
