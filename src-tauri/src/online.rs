// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The warning before Headstart first loads into a game that may ban players online
//! (`[game] online_warning`). Owner, 2026-12-04: "pop up a foregrounded 'hey don't play online
//! with this, if you're going to play online click CANCEL' type thing so they have to actively
//! choose to enable it ... this should show up however they launch". Every load goes through
//! `relays::load_backend`, which asks here after the anti-cheat checks have let the game
//! through, so a game they refuse never gets the question. The warning is a message box on a
//! thread of its own, so Headstart goes on serving other games while it is up. OK turns the game
//! on as the load that asked would have; Cancel leaves that process alone until it closes.

use std::collections::BTreeMap;
#[cfg(windows)]
use std::sync::mpsc;
#[cfg(windows)]
use std::time::{Duration, Instant};

use headstart_core::catalog::OnlineWarning;
use headstart_core::locale::{Language, Msg};
use headstart_core::{msg, process};
use headstart_core::profiled::{online_declined, online_warning, Profiled};
use tauri::{AppHandle, Manager};
#[cfg(windows)]
use windows_sys::core::BOOL;
#[cfg(windows)]
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
#[cfg(windows)]
use windows_sys::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
#[cfg(windows)]
use windows_sys::Win32::System::Threading::{AttachThreadInput, GetCurrentThreadId};
#[cfg(windows)]
use windows_sys::Win32::UI::WindowsAndMessaging::{
    BringWindowToTop, CallNextHookEx, EnumThreadWindows, GetClassNameW, GetForegroundWindow, GetWindowThreadProcessId, IsWindowVisible, MessageBoxW,
    IsIconic, PeekMessageW, SetDlgItemTextW, SetForegroundWindow, SetWindowsHookExW, ShowWindowAsync, UnhookWindowsHookEx, HCBT_ACTIVATE, HHOOK,
    IDCANCEL, IDOK, MB_DEFBUTTON2, MB_ICONWARNING, MB_OKCANCEL, MB_SETFOREGROUND, MB_TOPMOST, MSG, PM_NOREMOVE, SW_MINIMIZE, SW_RESTORE, WH_CBT,
};

use crate::enable::{enable_by_hand, Turned};
use crate::games::backends;
use crate::packages::Packages;
use crate::{applog, language, App};

/// What a load does about the warning, for one process.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Step {
    /// Nobody has asked this process yet: show the warning now.
    Ask,
    /// The warning is up: the load waits for the player.
    Waiting,
    /// The player clicked OK.
    Go,
    /// The process is left alone, and why: the player clicked Cancel, or the warning could not be shown.
    Refused(Msg),
}

/// Where a process stands with the warning.
#[derive(Debug, Clone, PartialEq, Eq)]
enum Standing {
    /// The warning is up. The loads that asked meanwhile turn the game on when the player
    /// clicks OK: by hand (try untested, accepted warning) if any load was by hand, else by
    /// Auto inject looking again (`None`).
    Asking(Option<(bool, bool)>),
    Answered(Result<(), Msg>),
}

/// The answers given for each process, by id, with when the process started, so a later process
/// given the same id is asked again.
#[derive(Default)]
pub struct Answers(BTreeMap<u32, (u64, Standing)>);

impl Answers {
    /// What a load into process `pid`, started at `started`, does now, `by_hand` being the load's
    /// (try untested, accepted warning) or `None` for Auto inject. The first asks, and marks the
    /// warning up, so a second load meanwhile waits rather than asking again, and is kept for OK.
    pub fn step(&mut self, pid: u32, started: u64, by_hand: Option<(bool, bool)>) -> Step {
        match self.0.get_mut(&pid) {
            Some((s, standing)) if *s == started => match standing {
                Standing::Asking(kept) => {
                    if by_hand.is_some() {
                        *kept = by_hand;
                    }
                    Step::Waiting
                }
                Standing::Answered(Ok(())) => Step::Go,
                Standing::Answered(Err(why)) => Step::Refused(why.clone()),
            },
            _ => {
                self.0.insert(pid, (started, Standing::Asking(by_hand)));
                Step::Ask
            }
        }
    }

    /// Keeps the player's answer for the process, `Err` with why it is left alone, and gives back
    /// how the loads that asked turn it on. `None` when the process is no longer the one asked about.
    pub fn answer(&mut self, pid: u32, started: u64, answer: Result<(), Msg>) -> Option<Option<(bool, bool)>> {
        let (_, standing) = self.0.get_mut(&pid).filter(|(s, _)| *s == started)?;
        let Standing::Asking(by_hand) = *standing else { return None };
        *standing = Standing::Answered(answer);
        Some(by_hand)
    }

    /// Whether the warning is up for process `pid`.
    pub fn asking(&self, pid: u32) -> bool {
        matches!(self.0.get(&pid), Some((_, Standing::Asking(_))))
    }

    /// Forgets an ask whose warning never went up.
    fn forget(&mut self, pid: u32) {
        self.0.remove(&pid);
    }

    /// Drops the processes `running` says have closed (id, start).
    pub fn forget_closed(&mut self, running: impl Fn(u32, u64) -> bool) {
        self.0.retain(|&pid, (started, _)| running(pid, *started));
    }
}

/// What came of the warning for a load.
pub enum Consent {
    /// The game's profile has no warning, or the player clicked OK.
    Given,
    /// The warning is up; once the player clicks OK the game is turned on as the load asked.
    /// The note, already on the game's page.
    Waiting(Msg),
}

/// Whether a load into the game in `pid` with `dll` may go ahead as far as the online warning
/// goes. `by_hand` is the load's (try untested, accepted warning), or `None` for Auto inject,
/// which looks at the game again once the player clicks OK. Err when the process is left alone.
pub fn consent(app: &AppHandle, pid: u32, dll: &std::path::Path, by_hand: Option<(bool, bool)>) -> Result<Consent, Msg> {
    // A backend already in the game was asked about when it went in, by this run of Headstart or the last.
    if headstart_core::inject::is_loaded(pid, dll).map_err(|e| e.to_string())? {
        return Ok(Consent::Given);
    }
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends(app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    let Some(Profiled::Named { game, online_warning: Some(warning), .. }) = id.info.profile else { return Ok(Consent::Given) };
    let started = process::started(pid).map_err(|e| e.to_string())?;
    let state = app.state::<App>();
    let step = {
        let mut answers = state.online.lock();
        answers.forget_closed(|p, s| process::started(p).is_ok_and(|now| now == s));
        answers.step(pid, started, by_hand)
    };
    let note = msg!("online.waiting", game = &game);
    match step {
        Step::Go => return Ok(Consent::Given),
        Step::Refused(why) => return Err(why),
        Step::Waiting => return Ok(Consent::Waiting(note)),
        Step::Ask => {}
    }
    state.auto_done.lock().insert(pid, Some(note.clone()));
    applog::line(&format!("online warning: asking the player about {game} (process {pid}) before Headstart loads into it"));
    let handle = app.clone();
    let named = game.clone();
    let spawned = std::thread::Builder::new()
        .name("online-warning".into())
        .spawn(move || answered(&handle, pid, started, &game, show(&game, &warning, pid)));
    if let Err(e) = spawned {
        state.online.lock().forget(pid);
        state.auto_done.lock().remove(&pid);
        return Err(msg!("online.not_shown", game = named).because(e));
    }
    Ok(Consent::Waiting(note))
}

/// Acts on the player's answer (`shown`: OK is true) for the process.
fn answered(app: &AppHandle, pid: u32, started: u64, game: &str, shown: Result<bool, String>) {
    let state = app.state::<App>();
    // A process that closed while the warning was up may have passed its id on to another.
    if !process::started(pid).is_ok_and(|now| now == started) {
        applog::line(&format!("online warning: {game} (process {pid}) closed before the player answered"));
        return;
    }
    let answer = match shown {
        Ok(true) => Ok(()),
        Ok(false) => {
            applog::line(&format!("online warning: the player clicked Cancel for {game} (process {pid}); Headstart leaves it alone until it closes"));
            Err(online_declined(game))
        }
        Err(e) => {
            applog::line(&format!("online warning: the warning for {game} (process {pid}) could not be shown, so Headstart leaves it alone: {e}"));
            Err(msg!("online.not_shown", game = game).because(e))
        }
    };
    let by_hand = state.online.lock().answer(pid, started, answer.clone());
    let Some(by_hand) = by_hand else {
        applog::line(&format!("online warning: {game} (process {pid}) closed before the player answered"));
        return;
    };
    if let Err(why) = answer {
        state.auto_done.lock().insert(pid, Some(why));
        return;
    }
    applog::line(&format!("online warning: the player clicked OK for {game} (process {pid})"));
    let Some((try_untested, accepted_warning)) = by_hand else {
        // Auto inject looks at it again, as after a package download.
        state.auto_done.lock().remove(&pid);
        return;
    };
    let ok = || msg!("online.button.ok");
    let note = match enable_by_hand(app, pid, try_untested, accepted_warning) {
        Ok(Turned::On { .. }) => msg!("online.on", ok = ok()),
        Ok(Turned::Waiting(why)) => why,
        Err(e) => e.within(msg!("online.failed_unsaid", ok = ok()), |why| msg!("online.failed", ok = ok(), why = why)),
    };
    applog::line(&format!("online warning: {game} (process {pid}): {note}"));
    state.auto_done.lock().insert(pid, Some(note));
}

#[cfg(windows)]
fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

/// What the warning's OK and Cancel buttons say in `lang`.
fn button_words(lang: &Language) -> (String, String) {
    (msg!("online.button.ok").said(lang), msg!("online.button.cancel").said(lang))
}

/// The warning about `game` in `lang`, whose buttons say `ok` and `cancel`, with the English
/// below it until a native speaker has checked the translation.
fn text_of(game: &str, warning: &OnlineWarning, lang: &Language, ok: &str, cancel: &str) -> String {
    let paragraphs = online_warning(game, warning, ok, cancel);
    let mut said: Vec<String> = paragraphs.iter().map(|p| p.said(lang)).collect();
    if paragraphs.iter().any(|p| p.unreviewed(lang)) {
        said.extend(paragraphs.iter().map(Msg::to_string));
    }
    said.join("\n\n")
}

/// Puts Headstart's words on the buttons of the next message box this thread shows, which Windows
/// gives the words of its own display language, and not of the language Headstart is shown in.
#[cfg(windows)]
struct ButtonWords;

/// The hook, and what the OK and Cancel buttons say.
#[cfg(windows)]
type Hooked = (HHOOK, Vec<u16>, Vec<u16>);

#[cfg(windows)]
thread_local! {
    static BUTTON_WORDS: std::cell::RefCell<Option<Hooked>> = const { std::cell::RefCell::new(None) };
}

#[cfg(windows)]
impl ButtonWords {
    fn set(ok: &str, cancel: &str) -> Result<ButtonWords, std::io::Error> {
        // SAFETY: a hook on this thread alone, taken off when this is dropped.
        let hook = unsafe { SetWindowsHookExW(WH_CBT, Some(put_button_words), std::ptr::null_mut(), GetCurrentThreadId()) };
        if hook.is_null() {
            return Err(std::io::Error::last_os_error());
        }
        BUTTON_WORDS.set(Some((hook, wide(ok), wide(cancel))));
        Ok(ButtonWords)
    }
}

#[cfg(windows)]
impl Drop for ButtonWords {
    fn drop(&mut self) {
        if let Some((hook, ..)) = BUTTON_WORDS.take() {
            // SAFETY: a hook this thread set and has not taken off.
            unsafe { UnhookWindowsHookEx(hook) };
        }
    }
}

#[cfg(windows)]
unsafe extern "system" fn put_button_words(code: i32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    if code == HCBT_ACTIVATE as i32 && is_dialog(wparam as HWND) {
        BUTTON_WORDS.with_borrow(|words| {
            if let Some((_, ok, cancel)) = words {
                // SAFETY: the box's window, and two strings that are NUL-terminated UTF-16.
                unsafe {
                    SetDlgItemTextW(wparam as HWND, IDOK, ok.as_ptr());
                    SetDlgItemTextW(wparam as HWND, IDCANCEL, cancel.as_ptr());
                }
            }
        });
    }
    // SAFETY: the arguments the hook was given.
    unsafe { CallNextHookEx(std::ptr::null_mut(), code, wparam, lparam) }
}

/// The words Windows puts on a message box's OK and Cancel buttons, from user32's MB_GetString,
/// which no header names; English where this Windows has none.
#[cfg(windows)]
fn windows_button_words() -> (String, String) {
    type MbGetString = unsafe extern "system" fn(u32) -> *const u16;
    let user32 = wide("user32.dll");
    // SAFETY: user32 is loaded, and MB_GetString takes the button's number and gives a string it keeps.
    let word = |button: u32, english: &str| unsafe {
        let Some(get) = GetProcAddress(GetModuleHandleW(user32.as_ptr()), c"MB_GetString".as_ptr() as *const u8) else { return english.to_string() };
        let text = std::mem::transmute::<unsafe extern "system" fn() -> isize, MbGetString>(get)(button);
        if text.is_null() {
            return english.to_string();
        }
        let len = (0..).take_while(|&i| *text.add(i) != 0).count();
        without_accelerator(&String::from_utf16_lossy(std::slice::from_raw_parts(text, len)))
    };
    (word(0, "OK"), word(1, "Cancel"))
}

/// A button's text as the player reads it: "&Cancel" without its mark, and "取消(&C)" without the
/// bracket at its end.
#[cfg(windows)]
fn without_accelerator(text: &str) -> String {
    let text = match text.find("(&") {
        Some(at) if text.ends_with(')') => &text[..at],
        _ => text,
    };
    text.replace('&', "").trim().to_string()
}

#[cfg(windows)]
/// How long the warning's window is looked for before bringing it to the front.
const FIND_WINDOW_FOR: Duration = Duration::from_secs(5);
#[cfg(windows)]
/// How long the game is given to minimise before the warning is set in front again.
const MINIMISE_FOR: Duration = Duration::from_secs(2);

#[cfg(windows)]
/// Shows the warning for `game` in front of everything and waits for the player: true for OK.
/// The box is topmost and asks for the foreground itself; a thread beside it takes the
/// foreground for it from the game, as Windows lets a program only when the program in front
/// shares its input (`to_front`).
fn show(game: &str, warning: &OnlineWarning, game_pid: u32) -> Result<bool, String> {
    let title = wide(&format!("Headstart: {game}"));
    let lang = language::shown();
    let (mut ok, mut cancel) = button_words(lang);
    // Kept until the box has closed.
    let _words = ButtonWords::set(&ok, &cancel)
        .inspect_err(|e| {
            applog::line(&format!("online warning: the warning's buttons keep Windows' own words: {e}"));
            (ok, cancel) = windows_button_words();
        });
    let text = wide(&text_of(game, warning, lang, &ok, &cancel));
    // SAFETY: no arguments.
    let thread = unsafe { GetCurrentThreadId() };
    let (done_tx, done_rx) = mpsc::channel::<()>();
    let fronting = std::thread::Builder::new()
        .name("online-warning-front".into())
        .spawn(move || to_front(thread, game_pid, &done_rx))
        .map_err(|e| format!("starting the thread that brings the warning to the front: {e}"))?;
    // SAFETY: both strings are NUL-terminated UTF-16 that outlive the call.
    let answer = unsafe {
        MessageBoxW(
            std::ptr::null_mut(),
            text.as_ptr(),
            title.as_ptr(),
            MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND,
        )
    };
    let box_error = std::io::Error::last_os_error();
    // The fronting thread gives up looking for a window once the box is gone.
    drop(done_tx);
    let fronted = fronting.join().expect("the thread that brings the warning to the front panicked");
    match &fronted {
        Fronted::Front => applog::line(&format!("online warning: the warning for {game} came to the front")),
        Fronted::Minimised(_) => applog::line(&format!(
            "online warning: Windows kept {game} in front of the warning, so Headstart minimised the game until the player answered"
        )),
        Fronted::Behind(why) => applog::line(&format!("online warning: the warning for {game} is on top but could not take the focus: {why}")),
        Fronted::NotFound => applog::line(&format!(
            "online warning: the warning for {game} was not found in {} s, so it was not brought to the front",
            FIND_WINDOW_FOR.as_secs()
        )),
        Fronted::Closed => {}
    }
    if let Fronted::Minimised(window) = fronted {
        let window = window as HWND;
        // SAFETY: a window handle; ShowWindowAsync and SetForegroundWindow fail harmlessly on one that has closed.
        unsafe {
            ShowWindowAsync(window, SW_RESTORE);
            SetForegroundWindow(window);
        }
    }
    match answer {
        IDOK => Ok(true),
        IDCANCEL => Ok(false),
        0 => Err(format!("MessageBoxW failed: {box_error}")),
        other => Err(format!("MessageBoxW gave the answer {other}, which is neither OK nor Cancel")),
    }
}

#[cfg(windows)]
/// What became of bringing the warning to the front.
enum Fronted {
    Front,
    /// The game's window (its handle) was minimised to let the warning in front.
    Minimised(isize),
    /// The box is up, topmost, but another window keeps the focus, and why.
    Behind(String),
    /// The box's window was not found in `FIND_WINDOW_FOR`.
    NotFound,
    /// The box closed before its window was found.
    Closed,
}

#[cfg(windows)]
/// Finds the warning's window, made on thread `thread`, and brings it to the front. Windows lets
/// a program take the foreground only in a few cases, one being that its thread shares input with
/// the window in front, so this thread attaches to that window's thread, sets the warning in
/// front and lets go. Where the game still keeps the foreground, its window (process `game_pid`)
/// is minimised and the warning set in front again; `show` puts it back once answered.
fn to_front(thread: u32, game_pid: u32, done: &mpsc::Receiver<()>) -> Fronted {
    let deadline = Instant::now() + FIND_WINDOW_FOR;
    let window = loop {
        if let Some(w) = dialog_of(thread) {
            break w;
        }
        if Instant::now() > deadline {
            return Fronted::NotFound;
        }
        if !matches!(done.recv_timeout(Duration::from_millis(20)), Err(mpsc::RecvTimeoutError::Timeout)) {
            return Fronted::Closed;
        }
    };
    // SAFETY: plain Win32 calls on a window handle and thread ids; each fails without harm on one that has gone.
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

#[cfg(windows)]
fn is_dialog(window: HWND) -> bool {
    let mut class = [0u16; 16];
    // SAFETY: `class` is writable for its length.
    let n = unsafe { GetClassNameW(window, class.as_mut_ptr(), class.len() as i32) };
    n > 0 && String::from_utf16_lossy(&class[..n as usize]) == "#32770"
}

#[cfg(windows)]
/// The visible dialog window thread `thread` has, if any.
fn dialog_of(thread: u32) -> Option<HWND> {
    unsafe extern "system" fn each(window: HWND, found: LPARAM) -> BOOL {
        // SAFETY: `found` is the address of the Option below, alive for the enumeration.
        if is_dialog(window) && unsafe { IsWindowVisible(window) } != 0 {
            unsafe { *(found as *mut Option<HWND>) = Some(window) };
            return 0;
        }
        1
    }
    let mut found: Option<HWND> = None;
    // SAFETY: the callback writes only through `found`, which outlives the call.
    unsafe { EnumThreadWindows(thread, Some(each), &mut found as *mut Option<HWND> as LPARAM) };
    found
}

/// Shows the warning for `game` and waits for the player: true for OK. On Linux the desktop's
/// own dialog tool shows it, zenity (GNOME, Cinnamon, Xfce) or kdialog (KDE), which ask the
/// window manager to put it in front; Cancel is the default, as on Windows.
#[cfg(not(windows))]
fn show(game: &str, warning: &OnlineWarning, _game_pid: u32) -> Result<bool, String> {
    use std::process::{Command, Stdio};
    let title = format!("Headstart: {game}");
    let lang = language::shown();
    let (ok, cancel) = button_words(lang);
    let text = text_of(game, warning, lang, &ok, &cancel);
    let tries: [(&str, Vec<String>); 2] = [
        (
            "zenity",
            vec![
                "--question".into(),
                "--icon=dialog-warning".into(),
                "--no-markup".into(),
                "--default-cancel".into(),
                format!("--ok-label={ok}"),
                format!("--cancel-label={cancel}"),
                format!("--title={title}"),
                format!("--text={text}"),
            ],
        ),
        (
            "kdialog",
            vec![
                "--title".into(),
                title.clone(),
                "--continue-label".into(),
                ok.clone(),
                "--cancel-label".into(),
                cancel.clone(),
                "--warningcontinuecancel".into(),
                text.clone(),
            ],
        ),
    ];
    let mut why = Vec::new();
    for (program, args) in tries {
        match Command::new(program).args(&args).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).status() {
            Ok(status) => {
                applog::line(&format!("online warning: {program} showed the warning for {game}"));
                // Both answer OK with 0 and Cancel, or a closed box, with 1.
                return match status.code() {
                    Some(0) => Ok(true),
                    Some(1) => Ok(false),
                    _ => Err(format!("{program} ended with {status} without an answer")),
                };
            }
            Err(e) => why.push(format!("{program}: {e}")),
        }
    }
    Err(format!("no dialog tool to show the warning with ({})", why.join("; ")))
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::locale;

    fn warning(advice: Option<&str>) -> OnlineWarning {
        OnlineWarning { why: String::new(), advice: advice.map(str::to_string) }
    }

    #[test]
    fn the_warning_names_its_own_buttons_in_every_language() {
        for lang in locale::languages() {
            let (ok, cancel) = button_words(lang);
            for word in [&ok, &cancel] {
                assert!((1..=14).contains(&word.chars().count()), "{}: {word:?} does not fit a button", lang.code);
            }
            let text = text_of("Sonic", &warning(Some("Never play Ranked, not even in a private match.")), lang, &ok, &cancel);
            assert!(text.contains(&ok) && text.contains(&cancel), "{}: {text}", lang.code);
        }
    }

    #[test]
    fn the_english_warning_reads_as_it_always_has() {
        assert_eq!(
            text_of("Sonic", &warning(None), locale::english(), "OK", "Cancel"),
            "Sonic may ban players who use outside tools online. Only play offline or on private servers with head tracking.\n\n\
             If you are going to play online, click Cancel, and Headstart leaves this run of the game alone.\n\n\
             Click OK to turn head tracking on."
        );
    }

    #[cfg(windows)]
    #[test]
    fn windows_button_words_have_no_accelerators() {
        assert_eq!(without_accelerator("&Cancel"), "Cancel");
        assert_eq!(without_accelerator("取消(&C)"), "取消");
        let (ok, cancel) = windows_button_words();
        assert!(!ok.is_empty() && !cancel.is_empty() && ok != cancel && !cancel.contains('&'), "{ok:?} {cancel:?}");
    }

    /// Shows a real message box, which closes itself at once.
    #[cfg(windows)]
    #[test]
    #[ignore = "shows a window"]
    fn a_message_box_s_buttons_get_the_words_they_are_given() {
        use windows_sys::Win32::UI::WindowsAndMessaging::{EndDialog, GetDlgItemTextW, SetTimer};
        thread_local!(static SAW: std::cell::RefCell<Vec<String>> = const { std::cell::RefCell::new(Vec::new()) });
        unsafe extern "system" fn look(_: HWND, _: u32, _: usize, _: u32) {
            // SAFETY: plain Win32 calls on this thread's own box.
            unsafe {
                let Some(window) = dialog_of(GetCurrentThreadId()) else { return };
                for id in [IDOK, IDCANCEL] {
                    let mut text = [0u16; 64];
                    let n = GetDlgItemTextW(window, id, text.as_mut_ptr(), text.len() as i32);
                    SAW.with_borrow_mut(|saw| saw.push(String::from_utf16_lossy(&text[..n as usize])));
                }
                EndDialog(window, IDCANCEL as isize);
            }
        }
        let saw = std::thread::spawn(|| {
            let _words = ButtonWords::set("Gut", "Abbrechen").unwrap();
            let (title, text) = (wide("Headstart test"), wide("closes by itself"));
            // SAFETY: both strings outlive the call, and the timer goes with the thread.
            let answer = unsafe {
                SetTimer(std::ptr::null_mut(), 0, 50, Some(look));
                MessageBoxW(std::ptr::null_mut(), text.as_ptr(), title.as_ptr(), MB_OKCANCEL | MB_DEFBUTTON2)
            };
            assert_eq!(answer, IDCANCEL);
            SAW.take()
        })
        .join()
        .unwrap();
        assert_eq!(saw[..2], ["Gut", "Abbrechen"]);
    }

    #[test]
    fn the_first_load_asks_and_a_second_one_meanwhile_waits() {
        let mut a = Answers::default();
        assert_eq!(a.step(7, 100, None), Step::Ask);
        assert!(a.asking(7));
        assert_eq!(a.step(7, 100, None), Step::Waiting);
        assert_eq!(a.step(8, 100, None), Step::Ask, "another process is asked for itself");
    }

    #[test]
    fn ok_lets_every_later_load_into_that_process_go() {
        let mut a = Answers::default();
        a.step(7, 100, Some((false, false)));
        assert_eq!(a.answer(7, 100, Ok(())), Some(Some((false, false))));
        assert!(!a.asking(7));
        assert_eq!(a.step(7, 100, None), Step::Go);
        assert_eq!(a.step(7, 100, Some((false, true))), Step::Go);
    }

    #[test]
    fn a_load_by_hand_while_auto_inject_asks_is_what_ok_turns_on() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        assert_eq!(a.step(7, 100, Some((false, true))), Step::Waiting);
        assert_eq!(a.step(7, 100, None), Step::Waiting, "Auto inject looking again keeps the load by hand");
        assert_eq!(a.answer(7, 100, Ok(())), Some(Some((false, true))));
        let mut auto = Answers::default();
        auto.step(7, 100, None);
        assert_eq!(auto.answer(7, 100, Ok(())), Some(None), "Auto inject alone looks again itself");
    }

    #[test]
    fn cancel_is_remembered_for_the_process_until_it_closes() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.answer(7, 100, Err(online_declined("Sonic")));
        assert_eq!(a.step(7, 100, Some((false, false))), Step::Refused(online_declined("Sonic")));
        assert_eq!(a.step(7, 100, None), Step::Refused(online_declined("Sonic")), "every later load too: by hand, Play, Auto inject");
        assert_eq!(a.answer(7, 100, Ok(())), None, "an answer is given once");
        assert_eq!(a.step(7, 100, None), Step::Refused(online_declined("Sonic")));
        a.forget_closed(|_, _| false);
        assert_eq!(a.step(7, 100, None), Step::Ask, "a closed process's answer is gone");
    }

    #[test]
    fn a_later_process_given_the_same_id_is_asked_again() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.answer(7, 100, Err("no".into()));
        assert_eq!(a.step(7, 200, None), Step::Ask);
        assert_eq!(a.answer(7, 100, Ok(())), None, "the old process's answer, arriving late, is not the new one's");
        assert_eq!(a.step(7, 200, None), Step::Waiting);
    }

    #[test]
    fn closed_processes_are_let_go_and_running_ones_kept() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.step(8, 100, None);
        a.answer(8, 100, Ok(()));
        a.forget_closed(|pid, _| pid == 8);
        assert_eq!(a.step(8, 100, None), Step::Go);
        assert_eq!(a.step(7, 100, None), Step::Ask);
    }
}
