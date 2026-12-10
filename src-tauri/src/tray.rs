// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The tray icon. Closing the window hides Headstart here, so the tracker keeps reaching the
//! games it turned on. Right-click gives the tracker's state, Open Headstart, the webcam's and
//! the tracker's Start and Stop, Recenter webcam while it runs, Stop mouse look while it runs,
//! Attach (the running games Headstart can turn on, the ones it has on ticked) and Exit; a left
//! click opens the window. The first time the window's close button hides Headstart here, a
//! notification says it is still running and how to quit; with `close_to_tray` off the close
//! button quits instead.
//!
//! On Linux the icon needs libayatana-appindicator, which tray-icon loads when the icon is made and
//! panics without, and a desktop that shows tray icons, which stock GNOME does not. Without
//! either, Headstart has no tray to come back from: the close button minimizes the window instead
//! of hiding it, and a login start puts it on the taskbar minimized. Whether the desktop shows
//! tray icons is asked off the main thread (`watch_for_tray`), and again at a close while the
//! answer is no, for a tray that started late.
//!
//! Window and tray calls made off the main thread wait on the main thread's event loop, and
//! the main thread runs the sync commands, which take App's locks. So nothing here is called
//! while an App lock is held: whether the window is focused is kept in App's flag.

use std::sync::atomic::{AtomicBool, Ordering};

use headstart_core::locale::{self, Language, Msg};
use headstart_core::msg;
use parking_lot::Mutex;
use serde::Serialize;
use tauri::menu::{CheckMenuItem, Menu, MenuItem, PredefinedMenuItem, Submenu};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_window_state::{StateFlags, WindowExt};

use crate::attach::{self, Item};
use crate::settings::{Edit, Setting};
use crate::tracker::Glance;
use crate::{language, App};

const ID: &str = "main";

/// Whether there is a tray icon the player can see, to bring the window back from.
static PRESENT: AtomicBool = AtomicBool::new(false);
/// Whether the icon was made, which a tray that starts later can still show.
#[cfg(target_os = "linux")]
static MADE: AtomicBool = AtomicBool::new(false);

/// Set once the minimized notice has been asked for in this run; notice::SHOWN is the tray's.
static MINIMIZE_SHOWN: AtomicBool = AtomicBool::new(false);

/// The flag that says the notice for `tray` (hidden to it, or minimized) was asked for in this run.
fn notice_shown(tray: bool) -> &'static AtomicBool {
    if tray {
        &notice::SHOWN
    } else {
        &MINIMIZE_SHOWN
    }
}

/// Whether Headstart has a tray icon the player can see.
pub fn present() -> bool {
    PRESENT.load(Ordering::Relaxed)
}

/// Whether a library tray-icon draws the icon with on Linux can be loaded: the ones
/// libappindicator-sys tries, in its order.
#[cfg(target_os = "linux")]
fn indicator_library() -> bool {
    ["libayatana-appindicator3.so.1", "libappindicator3.so.1", "libayatana-appindicator3.so", "libappindicator3.so"].iter().any(|name| {
        let name = std::ffi::CString::new(*name).expect("no NUL in a library name");
        // SAFETY: a NUL-terminated name. The library stays loaded for tray-icon, which loads it next.
        !unsafe { libc::dlopen(name.as_ptr(), libc::RTLD_LAZY) }.is_null()
    })
}

/// Whether the desktop shows tray icons, asked on its own thread so a bus or X server that never
/// answers costs no more than `within`. Not found out counts as no tray: a minimized window
/// always comes back, a window hidden to a tray nobody sees does not.
#[cfg(target_os = "linux")]
fn tray_shown_within(within: std::time::Duration) -> bool {
    let (tx, rx) = std::sync::mpsc::channel();
    let asked = std::thread::Builder::new().name("tray-host".into()).spawn(move || {
        let _ = tx.send(headstart_core::tray_host::shown());
    });
    asked.is_ok() && rx.recv_timeout(within) == Ok(Some(true))
}

/// Asks `tray_shown_within` until one says yes or `deadline` passes.
#[cfg(target_os = "linux")]
fn tray_shown_by(deadline: std::time::Instant) -> bool {
    use std::time::{Duration, Instant};
    loop {
        let left = deadline.saturating_duration_since(Instant::now());
        if tray_shown_within(left.max(Duration::from_millis(100))) {
            return true;
        }
        let left = deadline.saturating_duration_since(Instant::now());
        if left.is_zero() {
            return false;
        }
        std::thread::sleep(left.min(Duration::from_millis(500)));
    }
}

/// Finds out, off the main thread, whether the desktop shows the icon just made. At login the
/// tray may start after Headstart, so a hidden start gives it five seconds, then puts the window
/// on the taskbar minimized: hidden, it could not come back.
#[cfg(target_os = "linux")]
fn watch_for_tray(app: &AppHandle) {
    use std::time::{Duration, Instant};
    let hidden = !crate::startup::shows_window(&std::env::args().collect::<Vec<_>>());
    let app = app.clone();
    let watched = std::thread::Builder::new().name("tray-watch".into()).spawn(move || {
        if tray_shown_by(Instant::now() + Duration::from_secs(if hidden { 5 } else { 1 })) {
            PRESENT.store(true, Ordering::Relaxed);
            return;
        }
        crate::applog::line("no tray to show the icon in (no StatusNotifierWatcher on the session bus, nor an X11 system tray), so closing the window minimizes it");
        if hidden {
            let main = app.clone();
            if let Err(e) = app.run_on_main_thread(move || show_minimized(&main)) {
                crate::applog::line(&format!("could not put the window on the taskbar: {e}"));
            }
        }
    });
    if let Err(e) = watched {
        // As before this check: the icon was made, so it counts as seen.
        crate::applog::line(&format!("could not start looking for the tray, so it counts as there: {e}"));
        PRESENT.store(true, Ordering::Relaxed);
    }
}

/// Puts the window, hidden at login, on the taskbar minimized, as it was last placed. Left as it
/// is when something has shown it since.
#[cfg(target_os = "linux")]
fn show_minimized(app: &AppHandle) {
    let w = app.get_webview_window("main").expect("the main window exists");
    if w.is_visible().unwrap_or(true) {
        return;
    }
    let shown = (|| {
        if app.state::<App>().restore_maximized.swap(false, Ordering::Relaxed) {
            w.restore_state(StateFlags::MAXIMIZED)?;
        }
        w.show()?;
        w.minimize()
    })();
    if let Err(e) = shown {
        crate::applog::line(&format!("could not put the window on the taskbar: {e}"));
    }
}

/// Asks again whether there is a tray, when the icon was made but none was seen: a tray that
/// started late shows it now. Once, briefly: the close button waits on it.
fn tray_now() -> bool {
    #[cfg(target_os = "linux")]
    if !present() && MADE.load(Ordering::Relaxed) && tray_shown_within(std::time::Duration::from_millis(300)) {
        crate::applog::line("a tray shows the icon now, so closing the window hides it there");
        PRESENT.store(true, Ordering::Relaxed);
    }
    present()
}

/// The tooltip last set, so the once-a-second refresh only calls into the tray on a change.
pub struct Tooltip(Mutex<String>);

/// The tray's menu. Its items are made once and kept, so an item keeps its id while the menu
/// is open: the menu reports a click by id after it closes, and an id no longer in the menu
/// is a click lost. The lines that come and go are removed and put back, never made again.
/// A Start and its Stop are two items, so a click does what the line it was on said, even when
/// the state changed while the menu was open.
pub struct TrayMenu {
    menu: Menu<tauri::Wry>,
    status: MenuItem<tauri::Wry>,
    open: MenuItem<tauri::Wry>,
    attach: Submenu<tauri::Wry>,
    exit: MenuItem<tauri::Wry>,
    /// The lines of `KEPT`, in its order.
    kept: Vec<MenuItem<tauri::Wry>>,
    /// What the menu was last set to show.
    shown: Mutex<Controls>,
}

/// What the tray's menu shows outside the Attach submenu.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Controls {
    /// The code of the language the menu is in.
    pub lang: &'static str,
    pub status: String,
    /// What can be started or stopped, or `None` while settings.toml does not read.
    pub acts: Option<Acts>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Acts {
    pub webcam: bool,
    pub tracking: bool,
    pub port_failed: bool,
    pub mouse_look: bool,
}

/// The ids of the lines between the separator below Open Headstart and Attach, in menu order. None is a separator: Windows keeps no id for a separator, so one could not be taken
/// out again.
const KEPT: [&str; 7] = ["webcam-start", "webcam-stop", "recenter", "tracking-start", "tracking-stop", "tracking-retry", "mouse-look-stop"];
/// The position of the first of them: below the status line, a separator, Open Headstart and a
/// separator.
const KEPT_AT: usize = 4;

/// The ids of the `KEPT` lines the menu shows, in menu order. None while settings.toml does
/// not read: a line greyed once it is in the menu would still draw as if it could be clicked.
fn control_lines(acts: Option<Acts>) -> Vec<&'static str> {
    let Some(a) = acts else { return Vec::new() };
    let mut lines = if a.webcam { vec!["webcam-stop", "recenter"] } else { vec!["webcam-start"] };
    lines.push(if a.tracking { "tracking-stop" } else { "tracking-start" });
    if a.port_failed {
        lines.push("tracking-retry");
    }
    if a.mouse_look {
        lines.push("mouse-look-stop");
    }
    lines
}

/// What a line of `KEPT` says.
fn kept_text(id: &str) -> Msg {
    match id {
        "webcam-start" => msg!("tray.webcam_start"),
        "webcam-stop" => msg!("tray.webcam_stop"),
        "recenter" => msg!("tray.recenter"),
        "tracking-start" => msg!("tray.tracking_start"),
        "tracking-stop" => msg!("tray.tracking_stop"),
        "tracking-retry" => msg!("tray.tracking_retry"),
        "mouse-look-stop" => msg!("tray.mouse_look_stop"),
        id => unreachable!("{id} is no line of the tray menu"),
    }
}

/// What the window is told when the tray opens it on the Tracker page: why a tray item could
/// not do its job, or nothing when the page is where the job is done (choosing a camera).
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct TrayTracker {
    error: Option<Msg>,
}

/// The Attach submenu and the lines it shows, with the code of their language, so it is rebuilt only on a change. `None`
/// until the first build, and after a pick (Windows ticks a picked line itself).
pub struct AttachMenu {
    menu: Submenu<tauri::Wry>,
    shown: Mutex<Option<(&'static str, Lines)>>,
}

/// What the Attach submenu shows: the games, or why it shows none.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Lines {
    Games(Vec<Item>),
    Empty(String),
}

const ATTACH_PREFIX: &str = "attach:";

/// The Attach submenu's lines: a ticked, greyed line for a game Headstart has on (there is
/// nothing to pick), a line to pick for each other, and one greyed line saying why when
/// there is none. As (id, text, enabled, checked).
fn attach_lines(lines: &Lines, lang: &Language) -> Vec<(String, String, bool, bool)> {
    match lines {
        Lines::Games(items) if !items.is_empty() => {
            items.iter().map(|i| (format!("{ATTACH_PREFIX}{}", i.pid), menu_text(&i.label), !i.on, i.on)).collect()
        }
        Lines::Games(_) => vec![("attach-none".into(), menu_text(&msg!("tray.attach_none").said(lang)), false, false)],
        Lines::Empty(why) => vec![("attach-none".into(), menu_text(why), false, false)],
    }
}

/// `text` as a menu line that shows it whole: the menu takes a lone `&` as marking the next
/// character as the line's access key and does not draw it, and draws `&&` as one `&`.
fn menu_text(text: &str) -> String {
    text.replace('&', "&&")
}

/// The process id an Attach line's id names.
fn attach_pid(id: &str) -> Option<u32> {
    id.strip_prefix(ATTACH_PREFIX)?.parse().ok()
}

pub fn install(app: &AppHandle) -> tauri::Result<()> {
    let lang = language::shown();
    let text = |m: Msg| menu_text(&m.said(lang));
    let none = MenuItem::with_id(app, "attach-none", text(msg!("tray.attach_looking")), false, None::<&str>)?;
    let attach = Submenu::with_id_and_items(app, "attach", text(msg!("tray.attach")), true, &[&none])?;
    let starting = Controls { lang: &lang.code, status: msg!("tray.starting").said(lang), acts: None };
    let status = MenuItem::with_id(app, "status", menu_text(&starting.status), false, None::<&str>)?;
    let open = MenuItem::with_id(app, "open", text(msg!("tray.open")), true, None::<&str>)?;
    let mut kept = Vec::with_capacity(KEPT.len());
    for id in KEPT {
        kept.push(MenuItem::with_id(app, id, text(kept_text(id)), true, None::<&str>)?);
    }
    let exit = MenuItem::with_id(app, "exit", text(msg!("tray.exit")), true, None::<&str>)?;
    let menu = Menu::with_items(app, &[&status, &PredefinedMenuItem::separator(app)?, &open, &PredefinedMenuItem::separator(app)?, &attach, &PredefinedMenuItem::separator(app)?, &exit])?;
    let tray_menu = TrayMenu { menu: menu.clone(), status, open, attach: attach.clone(), exit, kept, shown: Mutex::new(starting.clone()) };
    apply(&tray_menu, &starting)?;
    app.manage(Tooltip(Mutex::new("HeadStart".into())));
    app.manage(tray_menu);
    app.manage(AttachMenu { menu: attach, shown: Mutex::new(None) });
    // Before anything else: a notification can already be on screen, from the update thread.
    #[cfg(not(windows))]
    notice::install(app);
    #[cfg(target_os = "linux")]
    if !indicator_library() {
        crate::applog::line("no tray icon: neither libayatana-appindicator3 nor libappindicator3 is installed, so closing the window minimizes it");
        // Posted from another thread: from the main thread, run_on_main_thread runs it at once,
        // before setup has placed the window.
        if !crate::startup::shows_window(&std::env::args().collect::<Vec<_>>()) {
            let app = app.clone();
            let posted = std::thread::Builder::new().name("tray-none".into()).spawn(move || {
                let main = app.clone();
                if let Err(e) = app.run_on_main_thread(move || show_minimized(&main)) {
                    crate::applog::line(&format!("could not put the window on the taskbar: {e}"));
                }
            });
            if let Err(e) = posted {
                crate::applog::line(&format!("could not put the window on the taskbar: {e}"));
            }
        }
        return Ok(());
    }
    let icon = app.default_window_icon().cloned().expect("the bundle sets a window icon");
    let tray = TrayIconBuilder::with_id(ID)
        .icon(icon)
        .tooltip("HeadStart")
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| menu_clicked(app, event.id().as_ref()))
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = event {
                show(tray.app_handle());
            }
        })
        .build(app)?;
    // The icon is made even where nothing shows it: libayatana-appindicator hands it to a tray
    // that starts later.
    #[cfg(target_os = "linux")]
    {
        MADE.store(true, Ordering::Relaxed);
        watch_for_tray(app);
    }
    #[cfg(not(target_os = "linux"))]
    PRESENT.store(true, Ordering::Relaxed);
    #[cfg(windows)]
    notice::install(app, tray.with_inner_tray_icon(|inner| inner.window_handle() as usize)?);
    #[cfg(not(windows))]
    let _ = &tray;
    Ok(())
}

/// Does what the menu line `id` that was clicked says.
fn menu_clicked(app: &AppHandle, id: &str) {
    match id {
        "open" => show(app),
        "exit" => app.exit(0),
        id => {
            if let Some(pid) = attach_pid(id) {
                // Windows has ticked the line; the next refresh sets it from the game.
                *app.state::<AttachMenu>().shown.lock() = None;
                let app = app.clone();
                std::thread::Builder::new()
                    .name("tray-attach".into())
                    .spawn(move || attach::picked(&app, pid))
                    .expect("starting the tray's attach thread");
            } else if let Some(act) = Act::from_id(id) {
                // Off the main thread: stopping the webcam joins its thread, and starting it
                // lists the cameras.
                let app = app.clone();
                std::thread::Builder::new()
                    .name("tray-act".into())
                    .spawn(move || {
                        let told = act.run(&app);
                        refresh(&app);
                        if let Some(told) = told {
                            show(&app);
                            app.emit("tray-tracker", told).expect("emitting tray-tracker");
                        }
                    })
                    .expect("starting the tray's thread");
            }
        }
    }
}

/// Sets the menu's lines to show `controls`. The lines that come and go are taken out or put
/// back in at their place; the rest are changed where they are.
fn apply(tray: &TrayMenu, controls: &Controls) -> tauri::Result<()> {
    let lang = locale::language(controls.lang).expect("the language HeadStart is shown in is one it has");
    let text = |m: Msg| menu_text(&m.said(lang));
    tray.status.set_text(menu_text(&controls.status))?;
    tray.open.set_text(text(msg!("tray.open")))?;
    tray.attach.set_text(text(msg!("tray.attach")))?;
    tray.exit.set_text(text(msg!("tray.exit")))?;
    for (id, item) in KEPT.iter().zip(&tray.kept) {
        item.set_text(text(kept_text(id)))?;
    }
    let lines = control_lines(controls.acts);
    let present: Vec<_> = tray.menu.items()?.iter().map(|i| i.id().clone()).collect();
    let wanted: Vec<_> = KEPT.iter().zip(&tray.kept).filter(|(id, _)| lines.contains(id)).map(|(_, item)| item).collect();
    for item in &tray.kept {
        if present.contains(item.id()) && !wanted.iter().any(|w| w.id() == item.id()) {
            tray.menu.remove(item)?;
        }
    }
    for (at, item) in wanted.into_iter().enumerate() {
        if !present.contains(item.id()) {
            tray.menu.insert(item, KEPT_AT + at)?;
        }
    }
    Ok(())
}

/// A tray item that starts or stops something.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Act {
    WebcamStart,
    WebcamStop,
    Recenter,
    Tracking(bool),
    RetryPort,
    MouseLookStop,
}

impl Act {
    fn from_id(id: &str) -> Option<Act> {
        Some(match id {
            "webcam-start" => Act::WebcamStart,
            "webcam-stop" => Act::WebcamStop,
            "recenter" => Act::Recenter,
            "tracking-start" => Act::Tracking(true),
            "tracking-stop" => Act::Tracking(false),
            "tracking-retry" => Act::RetryPort,
            "mouse-look-stop" => Act::MouseLookStop,
            _ => return None,
        })
    }

    /// Does what the item says, as the window's button for it does. The menu can be a second
    /// old, so a Start or Stop already done since it was drawn does nothing: starting the webcam
    /// again would restart it, and stopping it again would keep Auto webcam from starting it.
    /// What the window must show afterwards, if anything.
    fn run(self, app: &AppHandle) -> Option<TrayTracker> {
        let state = app.state::<App>();
        let webcam_running = || state.webcam.lock().as_ref().is_some_and(|r| r.running());
        let done: Result<(), Msg> = match self {
            Act::WebcamStart if webcam_running() => Ok(()),
            Act::WebcamStart => return start_webcam(app).unwrap_or_else(|e| Some(TrayTracker { error: Some(e) })),
            Act::WebcamStop if !webcam_running() => Ok(()),
            Act::WebcamStop => crate::webcam::stop_by_hand(&state).map_err(|e| msg!("tray.failed.stop_webcam").because(e)),
            Act::Recenter => {
                if let Some(r) = state.webcam.lock().as_ref().filter(|r| r.running()) {
                    r.recenter();
                }
                Ok(())
            }
            Act::Tracking(on) => state
                .ready()
                .map(|()| {
                    if state.tracker.lock().stopped == on {
                        state.reopen(|t| t.stopped = !on);
                    }
                })
                .map_err(|e| if on { msg!("tray.failed.start_tracking") } else { msg!("tray.failed.stop_tracking") }.because(e)),
            Act::RetryPort => state.ready().map(|()| state.retry_ports()).map_err(|e| msg!("tray.failed.open_port").because(e)),
            Act::MouseLookStop => {
                crate::mouse_look::stop(&state);
                Ok(())
            }
        };
        done.err().map(|e| TrayTracker { error: Some(e) })
    }
}

/// Starts the webcam on the camera the user chose. With none chosen the window
/// opens on that page to choose one, and a chosen camera that is not plugged in is said there.
fn start_webcam(app: &AppHandle) -> Result<Option<TrayTracker>, Msg> {
    let saved = app.state::<App>().settings_with(|f| f.webcam().camera).map_err(webcam_not_started)?;
    let Some(saved) = saved else { return Ok(Some(TrayTracker { error: None })) };
    let Some(camera) = crate::webcam::auto_camera(Some(saved)).map_err(webcam_not_started)? else {
        return Err(msg!("tray.failed.webcam_missing"));
    };
    crate::webcam::start_by_hand(app, camera).map_err(|why| why.within(webcam_not_started(""), |why| why))?;
    Ok(None)
}

fn webcam_not_started(why: impl ToString) -> Msg {
    msg!("tray.failed.start_webcam").because(why)
}

/// Sets the Attach submenu from the running games. Called with no App lock held.
pub fn refresh_attach(app: &AppHandle, lister: &mut attach::Lister) {
    let lang = language::shown();
    let listed = crate::games::backends(app).and_then(|b| {
        app.state::<App>().ready()?;
        lister.items(&b, app.state::<crate::packages::Packages>().catalog().as_deref(), lang)
    });
    let lines = match listed {
        Ok(items) => Lines::Games(items),
        Err(e) => Lines::Empty(msg!("tray.attach_failed").because(e).said(lang)),
    };
    {
        let menu = app.state::<AttachMenu>();
        let mut shown = menu.shown.lock();
        let now = Some((lang.code.as_str(), lines.clone()));
        if *shown == now {
            return;
        }
        *shown = now;
    }
    let main = app.clone();
    app.run_on_main_thread(move || {
        let menu = &main.state::<AttachMenu>().menu;
        for item in menu.items().expect("reading the Attach menu") {
            menu.remove(&item).expect("emptying the Attach menu");
        }
        for (id, text, enabled, checked) in attach_lines(&lines, lang) {
            let item = CheckMenuItem::with_id(&main, id, text, enabled, checked, None::<&str>).expect("making an Attach line");
            menu.append(&item).expect("adding an Attach line");
        }
    })
    .expect("posting the Attach menu to the main thread");
}

/// Brings the main window back from the tray or the taskbar, in front.
pub fn show(app: &AppHandle) {
    let w = app.get_webview_window("main").expect("the main window exists");
    if app.state::<App>().restore_maximized.swap(false, Ordering::Relaxed) {
        w.restore_state(StateFlags::MAXIMIZED).expect("restoring the window's maximised state");
    }
    w.show().expect("showing the window");
    w.unminimize().expect("unminimizing the window");
    w.set_focus().expect("focusing the window");
}

/// Hides the main window to the tray, which also takes it off the taskbar. With no tray it is
/// minimized instead: hidden, it could only come back by starting Headstart again.
fn put_away(window: &tauri::Window, tray: bool) {
    if tray {
        window.hide().expect("hiding the window");
    } else if let Err(e) = window.minimize() {
        crate::applog::line(&format!("could not minimize the window: {e}"));
    }
}

/// The window's close button. It hides Headstart to the tray (or minimizes it, with no tray), and
/// the first time says so in a notification, or quits Headstart when the player turned
/// `close_to_tray` off. While the settings cannot be read it only hides, since nothing could
/// record that the player was told.
pub fn close(window: &tauri::Window) {
    let app = window.app_handle();
    if app.state::<App>().settings_with(|f| f.close_to_tray()) == Ok(false) {
        app.exit(0);
        return;
    }
    let tray = tray_now();
    // Told apart: a player told about a tray on another desktop has not been told about this.
    match app.state::<App>().settings_with(|f| if tray { f.told_about_tray() } else { f.told_about_minimize() }) {
        Ok(told) => {
            put_away(window, tray);
            // The flag covers a second close before the background write of the told setting lands.
            if !told && !notice_shown(tray).swap(true, Ordering::Relaxed) {
                tell_still_running(app, tray);
            }
        }
        Err(_) => put_away(window, tray),
    }
}

fn tell_still_running(app: &AppHandle, tray: bool) {
    let text = if tray { still_running_text() } else { still_minimized_text() };
    if let Err(e) = notice::show(&language::say(&msg!("notice.tray.title")), &language::say(&text), false) {
        crate::applog::line(&format!("could not say that HeadStart is still running: {e}"));
        notice_shown(tray).store(false, Ordering::Relaxed);
        return;
    }
    crate::applog::line("the window closed, and a notification said HeadStart is still running");
    let app = app.clone();
    tauri::async_runtime::spawn_blocking(move || {
        let setting = if tray { Setting::ToldAboutTray(true) } else { Setting::ToldAboutMinimize(true) };
        if let Err(e) = app.state::<App>().change_settings(&Edit::Set { setting }) {
            crate::applog::line(&format!("could not record that HeadStart said it is still running, so it says so again next time: {}", e.message));
        }
    });
}

fn still_running_text() -> Msg {
    msg!("notice.tray.text", exit = msg!("tray.exit"))
}

/// What the first close says when there is no tray, so the window was minimized.
fn still_minimized_text() -> Msg {
    msg!("notice.minimized.text", setting = msg!("settings.tray.label"))
}

fn update_ready(version: &str) -> (Msg, Msg) {
    (msg!("notice.update.title", version = version), msg!("notice.update.text", update = msg!("update.action.install")))
}

/// A notification of games Headstart newly supports; a click on it opens the Games page.
pub fn tell_new_games(title: &Msg, text: &Msg) -> Result<(), String> {
    notice::show(&language::say(title), &language::say(text), true)
}

/// A notification that an update is downloaded and waits for the player's password.
pub fn tell_update_ready(version: &str) -> Result<(), String> {
    let (title, text) = update_ready(version);
    notice::show(&language::say(&title), &language::say(&text), false)
}

/// A notification from the tray icon itself (Shell_NotifyIcon's NIF_INFO), which Windows shows
/// as a toast for an app with a tray icon whether it was installed or not. tray-icon does not
/// offer one, so this reaches its icon through the icon's window, and opens Headstart when the
/// toast is clicked while it is on screen by watching that window's messages.
#[cfg(windows)]
mod notice {
    use std::sync::atomic::{AtomicBool, AtomicU32, AtomicUsize, Ordering};
    use std::sync::OnceLock;

    use tauri::AppHandle;
    use windows_sys::Win32::Foundation::{GetLastError, ERROR_TIMEOUT, HWND, LPARAM, LRESULT, WPARAM};
    use windows_sys::Win32::UI::Shell::{
        DefSubclassProc, SetWindowSubclass, Shell_NotifyIconW, NIF_INFO, NIIF_INFO, NIM_MODIFY, NIN_BALLOONUSERCLICK, NOTIFYICONDATAW,
    };

    /// The message tray-icon 0.21 registers its icon with (WM_USER_TRAYICON in its
    /// platform_impl/windows/mod.rs). Windows sends the toast's click to the icon's window as
    /// this message with NIN_BALLOONUSERCLICK in lParam.
    const TRAY_ICON_MESSAGE: u32 = 6002;

    /// Set once the notification has been asked for in this run.
    pub static SHOWN: AtomicBool = AtomicBool::new(false);
    static APP: OnceLock<AppHandle> = OnceLock::new();
    static WINDOW: AtomicUsize = AtomicUsize::new(0);
    /// The icon's id beside its window, found by the first notification. 0 is unknown.
    static ICON_ID: AtomicU32 = AtomicU32::new(0);
    /// The last notification told of new games, so a click on it opens the Games page.
    static OPENS_GAMES: AtomicBool = AtomicBool::new(false);

    /// Called once, on the main thread, which owns the icon's window.
    pub fn install(app: &AppHandle, window: usize) {
        APP.set(app.clone()).expect("the tray icon is installed once");
        WINDOW.store(window, Ordering::Relaxed);
        // SAFETY: `window` is tray-icon's live window for the icon, and this is its thread.
        let ok = unsafe { SetWindowSubclass(window as HWND, Some(watch), 1, 0) };
        assert!(ok != 0, "Windows refused to let HeadStart watch the tray icon's window");
    }

    unsafe extern "system" fn watch(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM, _id: usize, _data: usize) -> LRESULT {
        if msg == TRAY_ICON_MESSAGE && lparam as u32 == NIN_BALLOONUSERCLICK {
            let app = APP.get().expect("set before the window is watched");
            super::show(app);
            if OPENS_GAMES.load(Ordering::Relaxed) {
                crate::new_games::open_games_page(app);
            }
        }
        // SAFETY: passes the message on to tray-icon's own window procedure.
        unsafe { DefSubclassProc(hwnd, msg, wparam, lparam) }
    }

    /// `text`, or as many of its first characters as fit.
    fn wide<const N: usize>(text: &str) -> [u16; N] {
        let mut out = [0u16; N];
        let mut at = 0;
        for c in text.chars() {
            if at + c.len_utf16() >= N {
                break;
            }
            at += c.encode_utf16(&mut out[at..]).len();
        }
        out
    }

    /// Shows the notification. tray-icon keeps the icon's id to itself, but the icon's window
    /// is its own and holds only that icon, so the first id beside it that Windows accepts is
    /// the icon's.
    pub fn show(title: &str, text: &str, opens_games: bool) -> Result<(), String> {
        let window = WINDOW.load(Ordering::Relaxed);
        assert!(window != 0, "the tray icon is installed before a notification");
        // SAFETY: NOTIFYICONDATAW is plain data; zero is its empty value.
        let mut data: NOTIFYICONDATAW = unsafe { std::mem::zeroed() };
        data.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
        data.hWnd = window as HWND;
        data.uFlags = NIF_INFO;
        data.szInfoTitle = wide(title);
        data.szInfo = wide(text);
        data.dwInfoFlags = NIIF_INFO;
        let known = ICON_ID.load(Ordering::Relaxed);
        let ids = if known != 0 { known..=known } else { 1..=64 };
        for id in ids {
            data.uID = id;
            // SAFETY: `data` is filled in and sized as Windows expects.
            if unsafe { Shell_NotifyIconW(NIM_MODIFY, &data) } != 0 {
                ICON_ID.store(id, Ordering::Relaxed);
                OPENS_GAMES.store(opens_games, Ordering::Relaxed);
                return Ok(());
            }
            // A taskbar that does not answer would time out on every id in turn, with the window
            // thread waiting.
            // SAFETY: reads this thread's last error, set by the call above.
            if unsafe { GetLastError() } == ERROR_TIMEOUT {
                return Err("the taskbar did not answer".into());
            }
        }
        Err("Windows found no tray icon for HeadStart's notification".into())
    }

    #[cfg(test)]
    mod tests {
        #[test]
        fn a_notification_too_long_is_cut_between_characters() {
            assert_eq!(super::wide::<4>("abcd"), [97, 98, 99, 0]);
            assert_eq!(super::wide::<4>("ab\u{1F600}"), [97, 98, 0, 0], "no half of a surrogate pair");
            assert_eq!(super::wide::<3>("a"), [97, 0, 0]);
        }
    }
}

/// A desktop notification on Linux, through notify-send (libnotify), which every desktop's
/// notification daemon shows. Its Open action brings Headstart up, as a click on the Windows
/// toast does.
#[cfg(not(windows))]
mod notice {
    use std::process::{Command, Stdio};
    use std::sync::atomic::AtomicBool;
    use std::sync::OnceLock;

    use tauri::AppHandle;

    /// Set once the notification has been asked for in this run.
    pub static SHOWN: AtomicBool = AtomicBool::new(false);
    static APP: OnceLock<AppHandle> = OnceLock::new();

    pub fn install(app: &AppHandle) {
        APP.set(app.clone()).expect("the tray icon is installed once");
    }

    /// Shows the notification and returns; a thread waits for the player's click on it.
    pub fn show(title: &str, text: &str, opens_games: bool) -> Result<(), String> {
        let child = Command::new("notify-send")
            .args(["--app-name=HeadStart", "--icon=headstart", "--wait", &format!("--action=open={}", crate::language::say(&headstart_core::msg!("tray.open"))), "--", title, text])
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("running notify-send (from libnotify) to show a notification: {e}"))?;
        std::thread::Builder::new()
            .name("notification".into())
            .spawn(move || {
                let Ok(out) = child.wait_with_output() else { return };
                // notify-send prints the action's name when the player picks it.
                if String::from_utf8_lossy(&out.stdout).trim() == "open" {
                    let app = APP.get().expect("set before a notification");
                    super::show(app);
                    if opens_games {
                        crate::new_games::open_games_page(app);
                    }
                }
            })
            .map_err(|e| format!("starting the thread that waits on the notification: {e}"))?;
        Ok(())
    }
}

/// "Headstart" and the tracker's `state`, with `centre`, the webcam's centre prompt, on a second
/// line while the webcam has no centre.
fn tooltip(state: Msg, centre: Option<Msg>, lang: &Language) -> String {
    let state = msg!("tray.tooltip", state = state).said(lang);
    match centre {
        Some(prompt) => format!("{state}\n{}", prompt.said(lang)),
        None => state,
    }
}

/// The tracker's state in the title bar pill's words (`trackerLabel` in src/lib/tracker.ts).
fn state_text(tracker: &Glance, webcam: bool) -> Msg {
    if tracker.stopped {
        msg!("tracker.state.stopped")
    } else if tracker.idle {
        msg!("tracker.state.idle")
    } else if let Some(kind) = tracker.error {
        match kind {
            headstart_core::ports::PortErrorKind::InUse => msg!("tracker.state.port_in_use"),
            headstart_core::ports::PortErrorKind::Refused => msg!("tracker.state.port_refused"),
            headstart_core::ports::PortErrorKind::Other => msg!("tracker.state.port_failed"),
        }
    } else if tracker.live {
        if webcam {
            msg!("tracker.state.webcam_live")
        } else {
            msg!("tracker.state.tracker_live")
        }
    } else if webcam {
        msg!("tracker.state.waiting_webcam")
    } else {
        msg!("tracker.state.waiting_tracker")
    }
}

/// Sets the tooltip and the menu from the tracker's state. Called with no App lock held.
pub fn refresh(app: &AppHandle) {
    let state = app.state::<App>();
    let lang = language::shown();
    let (text, controls) = match state.ready() {
        Err(_) => {
            let text = msg!("tray.settings_unread").said(lang);
            (text.clone(), Controls { lang: &lang.code, status: text, acts: None })
        }
        Ok(()) => {
            let view = state.tracker.lock().glance();
            let (running, feeds, centred) = state
                .webcam
                .lock()
                .as_ref()
                .filter(|r| r.running())
                .map_or((false, false, true), |r| (true, r.feeds_headstart(view.port), r.centred()));
            let mouse_look = state.mouse_look.lock().as_ref().is_some_and(|r| r.running());
            let acts = Acts { webcam: running, tracking: !view.stopped, port_failed: view.port_failed, mouse_look };
            let status = state_text(&view, feeds);
            let controls = Controls { lang: &lang.code, status: status.said(lang), acts: Some(acts) };
            (tooltip(status, (feeds && !centred).then(|| msg!("webcam.centre_prompt")), lang), controls)
        }
    };
    refresh_menu(app, controls);
    // Posted under the lock, so the last tooltip posted is the one `last` holds.
    let tooltip = app.state::<Tooltip>();
    let mut last = tooltip.0.lock();
    if *last == text {
        return;
    }
    last.clone_from(&text);
    // The tray icon may only be touched on the main thread. Posting the call there, without
    // waiting for it, also keeps this thread from blocking on the event loop.
    let main = app.clone();
    app.run_on_main_thread(move || {
        if let Some(tray) = main.tray_by_id(ID) {
            tray.set_tooltip(Some(text)).expect("setting the tray tooltip");
        }
    })
    .expect("posting the tooltip to the main thread");
}

/// Sets the menu when what it shows changed. The tray's thread and the once-a-second refresh
/// both call this, so the change is posted under the lock: the main thread makes the changes
/// in the order `shown` took them, and the last one posted is what `shown` holds.
fn refresh_menu(app: &AppHandle, controls: Controls) {
    let menu = app.state::<TrayMenu>();
    let mut shown = menu.shown.lock();
    if *shown == controls {
        return;
    }
    shown.clone_from(&controls);
    let main = app.clone();
    app.run_on_main_thread(move || apply(&main.state::<TrayMenu>(), &controls).expect("setting the tray menu"))
        .expect("posting the tray menu to the main thread");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_attach_menu_ticks_and_greys_the_games_headstart_has_on() {
        let english = locale::english();
        let items = vec![
            Item { pid: 12, label: "F.E.A.R. (PunkBuster)".into(), on: false },
            Item { pid: 40, label: "Prey".into(), on: true },
        ];
        assert_eq!(
            attach_lines(&Lines::Games(items), english),
            vec![
                ("attach:12".to_string(), "F.E.A.R. (PunkBuster)".to_string(), true, false),
                ("attach:40".to_string(), "Prey".to_string(), false, true),
            ]
        );
        assert_eq!(
            attach_lines(&Lines::Games(Vec::new()), english),
            vec![("attach-none".to_string(), "No running game HeadStart can turn on".to_string(), false, false)]
        );
        assert_eq!(attach_lines(&Lines::Empty("why".into()), english), vec![("attach-none".to_string(), "why".to_string(), false, false)]);
        let ampersand = vec![Item { pid: 9, label: "Black & White".into(), on: false }];
        assert_eq!(attach_lines(&Lines::Games(ampersand), english)[0].1, "Black && White");
        assert_eq!(attach_lines(&Lines::Empty("reading R&D: denied".into()), english)[0].1, "reading R&&D: denied");
        assert_eq!(attach_pid("attach:12"), Some(12));
        assert_eq!(attach_pid("attach-none"), None);
        assert_eq!(attach_pid("open"), None);
    }

    #[test]
    fn the_menu_offers_what_can_be_started_or_stopped_now() {
        let idle = Acts { webcam: false, tracking: true, port_failed: false, mouse_look: false };
        assert_eq!(control_lines(Some(idle)), ["webcam-start", "tracking-stop"]);
        let busy = Acts { webcam: true, tracking: false, port_failed: true, mouse_look: true };
        let lines = control_lines(Some(busy));
        assert_eq!(lines, ["webcam-stop", "recenter", "tracking-start", "tracking-retry", "mouse-look-stop"]);
        let order: Vec<_> = KEPT.into_iter().filter(|id| lines.contains(id)).collect();
        assert_eq!(lines, order, "the lines are in KEPT's order");
        assert!(control_lines(None).is_empty());
    }

    #[test]
    fn every_kept_line_does_something() {
        for id in KEPT {
            assert!(Act::from_id(id).is_some(), "{id} does nothing");
            for lang in locale::languages() {
                assert!(!kept_text(id).said(lang).is_empty(), "{id} says nothing in {}", lang.code);
            }
        }
        assert_eq!(Act::from_id("webcam-stop"), Some(Act::WebcamStop));
        assert_eq!(Act::from_id("tracking-start"), Some(Act::Tracking(true)));
        assert_eq!(Act::from_id("open"), None);
        assert_eq!(Act::from_id("attach:12"), None);
    }

    #[test]
    fn the_tooltip_asks_for_the_webcam_s_centre_on_a_second_line_until_it_has_one() {
        let view = Glance { port: 4242, stopped: false, idle: false, error: None, live: false, port_failed: false };
        let english = locale::english();
        assert_eq!(tooltip(state_text(&view, true), None, english), "HeadStart: Waiting for webcam");
        assert_eq!(
            tooltip(state_text(&view, true), Some(msg!("webcam.centre_prompt")), english),
            "HeadStart: Waiting for webcam\nLook at the screen with your head level and hold still"
        );
    }

    #[test]
    fn every_language_fits_the_tooltip_and_the_notifications() {
        let units = |s: &str| s.encode_utf16().count();
        // With the webcam's centre prompt: the webcam is feeding Headstart then.
        let prompted = [msg!("tracker.state.webcam_live"), msg!("tracker.state.waiting_webcam")];
        let alone = [
            msg!("tracker.state.stopped"),
            msg!("tracker.state.idle"),
            msg!("tracker.state.port_in_use"),
            msg!("tracker.state.port_refused"),
            msg!("tracker.state.port_failed"),
            msg!("tracker.state.tracker_live"),
            msg!("tracker.state.waiting_tracker"),
        ];
        let counts = [1, 2, 3, 5, 11, 12, 21, 22, 25, 101, 999];
        let mut notices = vec![(msg!("notice.tray.title"), still_running_text()), (msg!("notice.tray.title"), still_minimized_text()), update_ready("100.100.100")];
        for total in counts {
            notices.extend([0, 1, 2, 5, 21, total - 1, total].into_iter().filter(|n| *n <= total).map(|n| crate::new_games::notice(total, n)));
        }
        let mut long = Vec::new();
        for lang in locale::languages() {
            let mut fits = |text: String, most: usize| {
                if units(&text) > most {
                    long.push(format!("{}: {} characters, and {most} fit: {text}", lang.code, units(&text)));
                }
            };
            for state in &prompted {
                fits(tooltip(state.clone(), Some(msg!("webcam.centre_prompt")), lang), 127);
            }
            for state in &alone {
                fits(tooltip(state.clone(), None, lang), 127);
            }
            fits(msg!("tray.settings_unread").said(lang), 127);
            for (title, text) in &notices {
                fits(title.said(lang), 63);
                fits(text.said(lang), 255);
            }
        }
        assert!(long.is_empty(), "{}", long.join("\n"));
    }
}
