// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's recenter key. While the webcam runs, a thread reads it about 100 times a second
//! with GetAsyncKeyState, the call core's hotkey poller uses, and a press recenters the webcam
//! while Headstart's own window, a game Headstart turned on, or the mouse look game is in front.
//! In Headstart's window a key typed into a text field or a key recorder is left to it. Anywhere
//! else the key does nothing.

use std::collections::HashMap;
use std::sync::atomic::Ordering;
use std::time::Duration;

use headstart_core::prefs::codec::{read_hotkeys, write_hotkeys, Binding, HotkeyKey};
use headstart_core::prefs::keys::KEYS;
use headstart_core::process;
use tauri::{AppHandle, Manager, State};

use crate::App;

/// The key a fresh settings file has.
pub const DEFAULT_KEY: &str = "Delete, Ctrl+Shift+R";

/// `Binding::modifiers` bits, in `keys::MODIFIERS` order.
const CTRL: u8 = 1;
const SHIFT: u8 = 2;

/// Reads the recenter key as the in-game keys' list syntax (`Home, Ctrl+Shift+R`), by name
/// only: Settings shows the key by its name, so a `0x` code is refused. Empty is no key.
pub fn parse(text: &str) -> Result<Vec<Binding>, String> {
    for item in text.split(',') {
        let key = item.rsplit('+').next().expect("split yields an item").trim();
        if key.len() >= 2 && key.as_bytes()[0] == b'0' && matches!(key.as_bytes()[1], b'x' | b'X') {
            return Err(format!("'{}' is a key code: the recenter key is set by name, such as Home or F9", key));
        }
    }
    read_hotkeys(text.as_bytes())
}

/// The canonical text of a parsed key.
pub fn write(bindings: &[Binding]) -> String {
    write_hotkeys(bindings)
}

/// Whether a binding whose key just went down fires with `held` modifiers, core's
/// `BindingFires` (key_binding_registration.h): a bare key fires unless Ctrl and Shift are
/// both held, and a chord fires while every modifier it names is held.
pub fn fires(binding: u8, held: u8) -> bool {
    if binding == 0 {
        return held & (CTRL | SHIFT) != CTRL | SHIFT;
    }
    held & binding == binding
}

fn vk(binding: &Binding) -> u8 {
    match binding.key {
        HotkeyKey::Named(index) => KEYS[index].vk.expect("parse takes only keys with a Windows code"),
        HotkeyKey::Code(code) => code,
    }
}

/// Key edges, tracked on every poll whoever is in front, so a key already down when it is
/// bound or when the game comes to the front fires only after it is let go and pressed again.
#[derive(Default)]
pub struct Edges {
    down: HashMap<u8, bool>,
    /// The poll before last's map, emptied and filled again by the next poll.
    spare: HashMap<u8, bool>,
}

impl Edges {
    /// One poll. `is_down` reads a key by its virtual-key code, `held` is the modifiers held
    /// now, and `allowed` says whether a window the key works in is in front. True when the
    /// recenter fires.
    pub fn poll(&mut self, bindings: &[Binding], is_down: impl Fn(u8) -> bool, held: u8, allowed: bool) -> bool {
        let mut fired = false;
        let mut seen = std::mem::take(&mut self.spare);
        seen.clear();
        for b in bindings {
            let code = vk(b);
            let now = *seen.entry(code).or_insert_with(|| is_down(code));
            let pressed = self.down.get(&code) == Some(&false) && now;
            if pressed && allowed && fires(b.modifiers, held) {
                fired = true;
            }
        }
        self.spare = std::mem::replace(&mut self.down, seen);
        fired
    }
}

#[cfg(windows)]
pub mod os {
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{GetAsyncKeyState, VK_CONTROL, VK_MENU, VK_SHIFT};

    pub fn is_down(vk: u8) -> bool {
        (unsafe { GetAsyncKeyState(i32::from(vk)) } as u16 & 0x8000) != 0
    }

    /// The modifiers held now, either side, as `Binding::modifiers` bits.
    pub fn held() -> u8 {
        let mut held = 0;
        for (bit, vk) in [(1u8, VK_CONTROL), (2, VK_SHIFT), (4, VK_MENU)] {
            if is_down(vk as u8) {
                held |= bit;
            }
        }
        held
    }
}

#[cfg(target_os = "linux")]
pub mod os {
    pub use headstart_core::input::is_down;

    /// The modifiers held now, either side, as `Binding::modifiers` bits.
    pub fn held() -> u8 {
        let mut held = 0;
        for (bit, vk) in [(1u8, 0x11u8), (2, 0x10), (4, 0x12)] {
            if is_down(vk) {
                held |= bit;
            }
        }
        held
    }
}

/// How often the recenter key is read, about core's hotkey poller's rate.
const KEY_POLL: Duration = Duration::from_millis(10);
/// How often the thread looks for a running webcam while there is none.
const IDLE_POLL: Duration = Duration::from_millis(250);

impl App {
    /// Whether `pid` is Headstart itself with no text field focused, a game Headstart turned on,
    /// or the mouse look game: the recenter key works only while one of those is in front.
    fn recenter_allowed(&self, pid: u32) -> bool {
        if pid == std::process::id() {
            return !self.typing.load(Ordering::Relaxed);
        }
        self.relays.lock().contains_key(&pid) || self.mouse_look.lock().as_ref().is_some_and(|r| r.running() && r.pid() == pid)
    }
}

/// Reads the recenter key for as long as Headstart runs, and recenters the webcam on a press.
pub fn poll_recenter_key(app: AppHandle) {
    std::thread::Builder::new()
        .name("recenter-key".into())
        .spawn(move || {
            let mut edges = Edges::default();
            // The key's text as last parsed, so it is parsed again only when the setting changes.
            let mut key: Option<String> = None;
            let mut bindings: Vec<Binding> = Vec::new();
            loop {
                std::thread::sleep(KEY_POLL);
                let state = app.state::<App>();
                // The key recenters only the webcam, so with no webcam running the thread
                // looks again in IDLE_POLL. Fresh edges keep a key held across the start from
                // firing until it is let go and pressed again.
                if !state.webcam.lock().as_ref().is_some_and(|r| r.running()) {
                    edges = Edges::default();
                    std::thread::sleep(IDLE_POLL);
                    continue;
                }
                let changed = state.settings_with(|f| {
                    let text = f.recenter_key();
                    (key.as_deref() != Some(text)).then(|| text.to_string())
                });
                match changed {
                    Ok(Some(text)) => {
                        bindings = parse(&text).expect("settings.toml holds the key's canonical text");
                        key = Some(text);
                    }
                    Ok(None) => {}
                    // An unreadable settings.toml has no key until it is answered.
                    Err(_) => {
                        bindings.clear();
                        key = None;
                    }
                }
                let allowed = process::foreground_pid().is_some_and(|pid| state.recenter_allowed(pid));
                if edges.poll(&bindings, os::is_down, os::held(), allowed) {
                    if let Some(r) = state.webcam.lock().as_ref().filter(|r| r.running()) {
                        r.recenter();
                    }
                }
            }
        })
        .expect("spawning the recenter key thread");
}

/// The window says whether a text field or a key recorder has focus.
#[tauri::command]
pub fn set_typing(state: State<'_, App>, typing: bool) {
    state.typing.store(typing, Ordering::Relaxed);
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;

    const HOME: u8 = 0x24;

    #[test]
    fn the_key_reads_by_name_refuses_a_code_and_empty_is_no_key() {
        assert_eq!(write(&parse("home, ctrl+shift+r").unwrap()), "Home, Ctrl+Shift+R");
        assert!(parse("0x24").unwrap_err().contains("key code"));
        assert!(parse("Ctrl+0x24").is_err());
        assert!(parse("").unwrap().is_empty());
        assert!(parse("  ").unwrap().is_empty());
    }

    #[test]
    fn ctrl_shift_home_does_not_fire_a_bare_home_and_shift_home_does() {
        assert!(!fires(0, CTRL | SHIFT));
        assert!(fires(0, SHIFT));
        assert!(fires(0, CTRL));
        assert!(fires(CTRL | SHIFT, CTRL | SHIFT | 4));
        assert!(!fires(CTRL | SHIFT, CTRL));
    }

    #[test]
    fn a_press_fires_only_while_allowed_and_a_held_key_needs_a_new_press() {
        let keys = parse("Home").unwrap();
        let down = Cell::new(true);
        let mut edges = Edges::default();
        assert!(!edges.poll(&keys, |_| down.get(), 0, true), "down when bound: no press yet");
        assert!(!edges.poll(&keys, |_| down.get(), 0, true));
        down.set(false);
        assert!(!edges.poll(&keys, |_| down.get(), 0, true));
        down.set(true);
        assert!(edges.poll(&keys, |_| down.get(), 0, true), "let go and pressed again");

        down.set(false);
        edges.poll(&keys, |_| down.get(), 0, false);
        down.set(true);
        assert!(!edges.poll(&keys, |_| down.get(), 0, false), "another program is in front");
        assert!(!edges.poll(&keys, |_| down.get(), 0, true), "still the same press when the game comes to the front");
    }

    #[test]
    fn a_bare_key_with_ctrl_and_shift_held_does_not_fire() {
        let keys = parse("Home").unwrap();
        let mut edges = Edges::default();
        edges.poll(&keys, |_| false, 0, true);
        assert!(!edges.poll(&keys, |vk| vk == HOME, CTRL | SHIFT, true));
    }
}
