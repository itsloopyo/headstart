// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Centring a windowed game's window on its monitor. Some games open their window at the
//! monitor's top left (BioShock Infinite); once Headstart has a game on, it moves that window to
//! the centre of the monitor it is on, once per window, and only while the game is starting: in
//! the first `STARTUP_TICKS` of its process. A window that covers its monitor
//! (fullscreen, borderless fullscreen) or is maximized is left where it is, the window is never
//! resized, and a window the player has dragged is never moved.

use std::collections::{BTreeMap, BTreeSet, HashSet};
use std::sync::{Mutex, OnceLock};

use windows_sys::Win32::Foundation::{HWND, LPARAM, RECT};
use windows_sys::Win32::Graphics::Dwm::{DwmGetWindowAttribute, DWMWA_EXTENDED_FRAME_BOUNDS};
use windows_sys::Win32::Graphics::Gdi::{GetMonitorInfoW, MonitorFromWindow, MONITORINFO, MONITOR_DEFAULTTONEAREST};
use windows_sys::Win32::UI::Accessibility::{SetWinEventHook, HWINEVENTHOOK};
use windows_sys::Win32::UI::HiDpi::{SetThreadDpiAwarenessContext, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    DispatchMessageW, EnumWindows, GetMessageW, GetWindow, GetWindowRect, GetWindowThreadProcessId, IsIconic, IsWindow, IsWindowVisible, IsZoomed,
    SetWindowPos, TranslateMessage, EVENT_SYSTEM_MOVESIZESTART, GW_OWNER, MSG, OBJID_WINDOW, SWP_ASYNCWINDOWPOS, SWP_NOACTIVATE, SWP_NOOWNERZORDER, SWP_NOSIZE,
    SWP_NOZORDER, WINEVENT_OUTOFCONTEXT, WINEVENT_SKIPOWNPROCESS,
};

use crate::Error;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Rect {
    pub left: i32,
    pub top: i32,
    pub right: i32,
    pub bottom: i32,
}

impl Rect {
    fn width(&self) -> i32 {
        self.right - self.left
    }
    fn height(&self) -> i32 {
        self.bottom - self.top
    }
    fn covers(&self, other: &Rect) -> bool {
        self.left <= other.left && self.top <= other.top && self.right >= other.right && self.bottom >= other.bottom
    }
}

impl From<RECT> for Rect {
    fn from(r: RECT) -> Self {
        Rect { left: r.left, top: r.top, right: r.right, bottom: r.bottom }
    }
}

/// A game's main window as `placement` reads it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Window {
    /// `GetWindowRect`: what `SetWindowPos` places, invisible resize borders included.
    pub frame: Rect,
    /// What shows on screen (DWM's extended frame bounds): what is centred.
    pub shown: Rect,
    /// The monitor the window is mostly on, and the part of it the taskbar leaves.
    pub monitor: Rect,
    pub work: Rect,
    pub maximized: bool,
    pub minimized: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Placement {
    /// Not decided yet: the window is minimized.
    Wait,
    /// Left where it is, for good.
    Leave(&'static str),
    /// `SetWindowPos` to this top left, size unchanged.
    MoveTo { x: i32, y: i32 },
}

/// Within this many pixels of the centre counts as centred: a game that centres itself by its
/// client area (half a title bar off) or on the work area (half a taskbar off) is left alone.
/// Pacific Drive opened 39 pixels above where Headstart centres it on a 5120x1440 screen
/// (headstart.log, 2026-12-04).
const CENTRED_WITHIN: i32 = 48;

/// How long after its process starts a game's windows are still placed (owner, 2026-12-04: "at
/// game startup is fine"): a game Auto head tracking attaches to later, or one Headstart finds already
/// on after a restart, is left as it is. Deus Ex: Human Revolution showed its 640x480 game window
/// at the top left 36 seconds after Play turned it on, after its launcher (headstart.log,
/// 2026-12-04); the rest is room for a player who stays longer in a launcher.
const STARTUP_TICKS: u64 = 120 * 10_000_000;

fn placement(w: &Window) -> Placement {
    if w.minimized {
        return Placement::Wait;
    }
    if w.maximized {
        return Placement::Leave("maximized");
    }
    if w.shown.covers(&w.monitor) {
        return Placement::Leave("covers its monitor (fullscreen or borderless)");
    }
    // The centre of the monitor, kept inside the work area where it fits (off the taskbar), and
    // with the title bar on screen where it does not.
    let fit = |centred: i32, size: i32, lo: i32, hi: i32| if size <= hi - lo { centred.clamp(lo, hi - size) } else { lo };
    let x = fit(w.monitor.left + (w.monitor.width() - w.shown.width()) / 2, w.shown.width(), w.work.left, w.work.right);
    let y = fit(w.monitor.top + (w.monitor.height() - w.shown.height()) / 2, w.shown.height(), w.work.top, w.work.bottom);
    if (w.shown.left - x).abs() <= CENTRED_WITHIN && (w.shown.top - y).abs() <= CENTRED_WITHIN {
        return Placement::Leave("already centred");
    }
    Placement::MoveTo { x: w.frame.left + (x - w.shown.left), y: w.frame.top + (y - w.shown.top) }
}

/// Windows the player has started to drag or size, by handle, since `watch_player_moves`.
fn moved_by_player() -> &'static Mutex<HashSet<isize>> {
    static MOVED: OnceLock<Mutex<HashSet<isize>>> = OnceLock::new();
    MOVED.get_or_init(|| Mutex::new(HashSet::new()))
}

unsafe extern "system" fn on_move_size_start(_: HWINEVENTHOOK, _: u32, hwnd: HWND, object: i32, _: i32, _: u32, _: u32) {
    if object == OBJID_WINDOW && !hwnd.is_null() {
        moved_by_player().lock().unwrap().insert(hwnd as isize);
    }
}

/// Starts noting every window the player drags or sizes (Windows' move and size loop, which
/// only a person starts). Run once, before games are centred: a window moved before this ran
/// is not known to have been.
pub fn watch_player_moves() -> Result<(), Error> {
    let (tx, rx) = std::sync::mpsc::channel::<Result<(), Error>>();
    std::thread::Builder::new()
        .name("window-moves".into())
        .spawn(move || {
            let hook = unsafe {
                SetWinEventHook(
                    EVENT_SYSTEM_MOVESIZESTART,
                    EVENT_SYSTEM_MOVESIZESTART,
                    std::ptr::null_mut(),
                    Some(on_move_size_start),
                    0,
                    0,
                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS,
                )
            };
            if hook.is_null() {
                tx.send(Err(Error::Invalid("SetWinEventHook for window moves failed".into()))).expect("the starter waits");
                return;
            }
            tx.send(Ok(())).expect("the starter waits");
            // Out-of-context events arrive through this thread's message queue.
            let mut msg: MSG = unsafe { std::mem::zeroed() };
            loop {
                match unsafe { GetMessageW(&mut msg, std::ptr::null_mut(), 0, 0) } {
                    0 => return,
                    -1 => {
                        eprintln!("headstart: the window-moves thread stopped: GetMessageW failed: {}", std::io::Error::last_os_error());
                        return;
                    }
                    _ => unsafe {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    },
                }
            }
        })
        .map_err(|e| Error::Io { what: "starting the window-moves thread".into(), source: e })?;
    rx.recv().expect("the window-moves thread answers")
}

/// The time now, as `process::started` gives a process's start: a FILETIME in 100 ns ticks.
fn now_ticks() -> u64 {
    let mut t = windows_sys::Win32::Foundation::FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
    unsafe { windows_sys::Win32::System::SystemInformation::GetSystemTimeAsFileTime(&mut t) };
    (u64::from(t.dwHighDateTime) << 32) | u64::from(t.dwLowDateTime)
}

struct Largest {
    pid: u32,
    best: Option<(HWND, i64)>,
}

unsafe extern "system" fn collect_largest(hwnd: HWND, lparam: LPARAM) -> windows_sys::core::BOOL {
    let out = &mut *(lparam as *mut Largest);
    let mut pid = 0u32;
    GetWindowThreadProcessId(hwnd, &mut pid);
    if pid != out.pid || IsWindowVisible(hwnd) == 0 || !GetWindow(hwnd, GW_OWNER).is_null() {
        return 1;
    }
    let mut r: RECT = std::mem::zeroed();
    if GetWindowRect(hwnd, &mut r) == 0 {
        return 1;
    }
    let area = (r.right - r.left) as i64 * (r.bottom - r.top) as i64;
    if area > 0 && out.best.is_none_or(|(_, a)| area > a) {
        out.best = Some((hwnd, area));
    }
    1
}

/// The process's largest visible, unowned top-level window: the game's own, not a splash or a
/// dialog it owns.
fn main_window(pid: u32) -> Result<Option<HWND>, Error> {
    let mut l = Largest { pid, best: None };
    if unsafe { EnumWindows(Some(collect_largest), &mut l as *mut _ as LPARAM) } == 0 {
        return Err(crate::win::os_error("EnumWindows"));
    }
    Ok(l.best.map(|(h, _)| h))
}

fn read(hwnd: HWND) -> Result<Window, Error> {
    let mut frame: RECT = unsafe { std::mem::zeroed() };
    if unsafe { GetWindowRect(hwnd, &mut frame) } == 0 {
        return Err(crate::win::os_error("GetWindowRect"));
    }
    let mut shown: RECT = unsafe { std::mem::zeroed() };
    let hr = unsafe { DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS as u32, &mut shown as *mut _ as *mut _, std::mem::size_of::<RECT>() as u32) };
    if hr < 0 {
        return Err(Error::Invalid(format!("DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS) failed: 0x{:08x}", hr as u32)));
    }
    let monitor = unsafe { MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) };
    let mut info: MONITORINFO = unsafe { std::mem::zeroed() };
    info.cbSize = std::mem::size_of::<MONITORINFO>() as u32;
    if unsafe { GetMonitorInfoW(monitor, &mut info) } == 0 {
        return Err(crate::win::os_error("GetMonitorInfoW for the window's monitor"));
    }
    Ok(Window {
        frame: frame.into(),
        shown: shown.into(),
        monitor: info.rcMonitor.into(),
        work: info.rcWork.into(),
        maximized: unsafe { IsZoomed(hwnd) } != 0,
        minimized: unsafe { IsIconic(hwnd) } != 0,
    })
}

/// What happened to one game's window, for the log.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Placed {
    Moved { pid: u32, from: (i32, i32), to: (i32, i32) },
    Left { pid: u32, why: &'static str },
}

/// Windows already centred or left, by handle: each is placed once, and only in its game's
/// first `STARTUP_TICKS`. A window is placed only
/// once it reads the same on two looks in a row, so one the game is still sizing, moving or
/// switching out of fullscreen is not decided on early.
#[derive(Default)]
pub struct Placer {
    done: BTreeSet<isize>,
    last: BTreeMap<isize, Window>,
}

impl Placer {
    /// Centres the main window of each game in `games` (the ones Headstart has on) that has not
    /// been placed yet. An error for one game does not stop the others; each is returned.
    pub fn step(&mut self, games: &[u32]) -> Vec<Result<Placed, (u32, Error)>> {
        // Physical pixels for every call below, whatever the process declared: DWM's frame
        // bounds are always physical.
        unsafe { SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) };
        let alive = |&h: &isize| unsafe { IsWindow(h as HWND) } != 0;
        self.done.retain(alive);
        self.last.retain(|h, _| alive(h));
        moved_by_player().lock().unwrap().retain(alive);
        let now = now_ticks();
        let mut out = Vec::new();
        for &pid in games {
            match crate::process::started(pid) {
                Ok(started) if now.saturating_sub(started) > STARTUP_TICKS => continue,
                Ok(_) => {}
                Err(e) => {
                    out.push(Err((pid, e)));
                    continue;
                }
            }
            match self.place(pid) {
                Ok(Some(p)) => out.push(Ok(p)),
                Ok(None) => {}
                Err(e) => out.push(Err((pid, e))),
            }
        }
        out
    }

    fn place(&mut self, pid: u32) -> Result<Option<Placed>, Error> {
        let Some(hwnd) = main_window(pid)? else { return Ok(None) };
        let key = hwnd as isize;
        if self.done.contains(&key) {
            return Ok(None);
        }
        if moved_by_player().lock().unwrap().contains(&key) {
            self.done.insert(key);
            return Ok(Some(Placed::Left { pid, why: "the player has moved it" }));
        }
        let w = match read(hwnd) {
            Ok(w) => w,
            Err(e) => {
                // Said once, not every second.
                self.done.insert(key);
                return Err(e);
            }
        };
        if self.last.insert(key, w) != Some(w) {
            return Ok(None);
        }
        match placement(&w) {
            Placement::Wait => Ok(None),
            Placement::Leave(why) => {
                self.done.insert(key);
                Ok(Some(Placed::Left { pid, why }))
            }
            Placement::MoveTo { x, y } => {
                // Placed once whether or not the move takes, so a failure is said once.
                self.done.insert(key);
                // Asynchronous: a game busy loading on its window's thread does not hold Headstart.
                let flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
                if unsafe { SetWindowPos(hwnd, std::ptr::null_mut(), x, y, 0, 0, flags) } == 0 {
                    return Err(crate::win::os_error(format!("SetWindowPos moving process {pid}'s window to {x},{y}")));
                }
                Ok(Some(Placed::Moved { pid, from: (w.frame.left, w.frame.top), to: (x, y) }))
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MONITOR: Rect = Rect { left: 0, top: 0, right: 2560, bottom: 1440 };
    const WORK: Rect = Rect { left: 0, top: 0, right: 2560, bottom: 1392 };

    /// A window with Windows 11's 7-pixel invisible borders left, right and below.
    fn at(left: i32, top: i32, w: i32, h: i32) -> Window {
        let shown = Rect { left, top, right: left + w, bottom: top + h };
        let frame = Rect { left: left - 7, top, right: left + w + 7, bottom: top + h + 7 };
        Window { frame, shown, monitor: MONITOR, work: WORK, maximized: false, minimized: false }
    }

    #[test]
    fn a_window_at_the_top_left_moves_to_the_centre_of_the_monitor_by_what_shows() {
        let w = at(0, 0, 1280, 720);
        // Shown at the monitor's centre (640, 360): the frame sits 7 pixels left of what shows.
        assert_eq!(placement(&w), Placement::MoveTo { x: 633, y: 360 });
        assert_eq!(placement(&at(640, 360, 1280, 720)), Placement::Leave("already centred"));
        // Centred on the work area, or by its client area: near enough.
        assert_eq!(placement(&at(640, 336, 1280, 720)), Placement::Leave("already centred"));
        assert_eq!(placement(&at(640, 345, 1280, 720)), Placement::Leave("already centred"));
        assert_eq!(placement(&at(640, 321, 1280, 720)), Placement::Leave("already centred"));
    }

    #[test]
    fn fullscreen_borderless_and_maximized_windows_stay() {
        let mut full = at(0, 0, 2560, 1440);
        full.frame = full.shown;
        assert_eq!(placement(&full), Placement::Leave("covers its monitor (fullscreen or borderless)"));
        let mut max = at(0, 0, 2560, 1392);
        max.maximized = true;
        assert_eq!(placement(&max), Placement::Leave("maximized"));
    }

    #[test]
    fn a_minimized_window_waits_and_one_taller_than_the_work_area_keeps_its_title_bar() {
        let mut min = at(0, 0, 1280, 720);
        min.minimized = true;
        assert_eq!(placement(&min), Placement::Wait);
        // 1440 tall shown on a 1392 work area, not covering the monitor's width.
        assert_eq!(placement(&at(0, 30, 1920, 1440)), Placement::MoveTo { x: 313, y: 0 });
        // One that fits the work area only just is kept off the taskbar.
        assert_eq!(placement(&at(0, 0, 1280, 1380)), Placement::MoveTo { x: 633, y: 12 });
    }

    #[test]
    fn a_window_on_a_second_monitor_centres_on_that_one() {
        let mut w = at(2560, 0, 1280, 720);
        w.monitor = Rect { left: 2560, top: 0, right: 4480, bottom: 1080 };
        w.work = Rect { left: 2560, top: 0, right: 4480, bottom: 1040 };
        assert_eq!(placement(&w), Placement::MoveTo { x: 2560 + 320 - 7, y: 180 });
    }
}
