// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The windows of Wine programs, through X11: the window manager's client list, each window's
//! _NET_WM_PID (Wine sets it to the Unix process id, which in a sandbox can be the sandbox's
//! own; a native game may set none) and title, the active window, and closing
//! one; and the input the hotkeys and mouse look need: the keyboard's state, the pointer's
//! buttons and cursor, and relative mouse moves through XTEST. Wine draws through X11 unless its
//! Wayland driver is chosen, so under a Wayland desktop the games' windows are XWayland's. One
//! connection is kept, and made again after an error.

use std::collections::BTreeMap;
use std::sync::Mutex;

use x11rb::connection::Connection;
use x11rb::protocol::res::{ClientIdMask, ClientIdSpec, ConnectionExt as _};
use x11rb::protocol::xfixes::ConnectionExt as _;
use x11rb::protocol::xproto::{Atom, AtomEnum, ClientMessageEvent, ConnectionExt, EventMask, KeyButMask, Keycode, Window, MOTION_NOTIFY_EVENT};
use x11rb::protocol::xtest::ConnectionExt as _;
use x11rb::rust_connection::RustConnection;

struct Display {
    conn: RustConnection,
    root: Window,
    atoms: Atoms,
    /// Each keycode's keysyms, as the keyboard mapping had them at connect.
    keysyms: BTreeMap<Keycode, Vec<u32>>,
    xfixes: bool,
}

struct Atoms {
    client_list: Atom,
    active_window: Atom,
    wm_pid: Atom,
    wm_name: Atom,
    utf8_string: Atom,
    wm_protocols: Atom,
    wm_delete_window: Atom,
}

static DISPLAY: Mutex<Option<Display>> = Mutex::new(None);

fn connect() -> Option<Display> {
    std::env::var_os("DISPLAY")?;
    let (conn, screen) = x11rb::connect(None).ok()?;
    let root = conn.setup().roots.get(screen)?.root;
    let atom = |name: &str| -> Option<Atom> { Some(conn.intern_atom(false, name.as_bytes()).ok()?.reply().ok()?.atom) };
    let atoms = Atoms {
        client_list: atom("_NET_CLIENT_LIST")?,
        active_window: atom("_NET_ACTIVE_WINDOW")?,
        wm_pid: atom("_NET_WM_PID")?,
        wm_name: atom("_NET_WM_NAME")?,
        utf8_string: atom("UTF8_STRING")?,
        wm_protocols: atom("WM_PROTOCOLS")?,
        wm_delete_window: atom("WM_DELETE_WINDOW")?,
    };
    let (min, max) = (conn.setup().min_keycode, conn.setup().max_keycode);
    let mapping = conn.get_keyboard_mapping(min, max - min + 1).ok()?.reply().ok()?;
    let per = usize::from(mapping.keysyms_per_keycode.max(1));
    let keysyms = mapping.keysyms.chunks(per).zip(min..=max).map(|(syms, code)| (code, syms.to_vec())).collect();
    // XFixes answers the cursor's image only once its version is asked.
    let xfixes = conn.xfixes_query_version(4, 0).ok().and_then(|c| c.reply().ok()).is_some();
    Some(Display { conn, root, atoms, keysyms, xfixes })
}

/// Runs `f` on the display, connecting first where there is no connection, and once more on a
/// fresh connection when `f` fails on a kept one. `None` with no display to reach.
fn with_display<T>(f: impl Fn(&Display) -> Option<T>) -> Option<T> {
    let mut kept = DISPLAY.lock().unwrap_or_else(|p| p.into_inner());
    if let Some(d) = kept.as_ref() {
        if let Some(t) = f(d) {
            return Some(t);
        }
    }
    *kept = connect();
    f(kept.as_ref()?)
}

impl Display {
    fn windows(&self) -> Option<Vec<Window>> {
        let reply = self.conn.get_property(false, self.root, self.atoms.client_list, AtomEnum::WINDOW, 0, u32::MAX).ok()?.reply().ok()?;
        let windows = reply.value32()?.collect();
        Some(windows)
    }

    /// The process a window is of, by its id here. None for one whose ids cannot be read: the id
    /// the window names may be another process's here. The truck simulators' Linux versions name
    /// none, so theirs is the process that made the window.
    fn pid(&self, w: Window) -> Option<u32> {
        let Some(named) = self.named_pid(w) else { return self.connected_pid(w) };
        let Some(connected) = self.connected_pid(w).filter(|c| *c != named) else { return Some(named) };
        Some(if super::file_pid(connected).ok()? == named { connected } else { named })
    }

    /// The process whose connection made the window, as the X server sees it.
    fn connected_pid(&self, w: Window) -> Option<u32> {
        let spec = ClientIdSpec { client: w, mask: ClientIdMask::LOCAL_CLIENT_PID };
        let reply = self.conn.res_query_client_ids(&[spec]).ok()?.reply().ok()?;
        reply.ids.iter().find(|id| id.spec.mask == ClientIdMask::LOCAL_CLIENT_PID)?.value.first().copied()
    }

    fn named_pid(&self, w: Window) -> Option<u32> {
        let reply = self.conn.get_property(false, w, self.atoms.wm_pid, AtomEnum::CARDINAL, 0, 1).ok()?.reply().ok()?;
        let pid = reply.value32()?.next();
        pid
    }

    fn title(&self, w: Window) -> Option<String> {
        let utf8 = self.conn.get_property(false, w, self.atoms.wm_name, self.atoms.utf8_string, 0, 1024).ok()?.reply().ok()?;
        let bytes = if utf8.value.is_empty() {
            self.conn.get_property(false, w, AtomEnum::WM_NAME, AtomEnum::STRING, 0, 1024).ok()?.reply().ok()?.value
        } else {
            utf8.value
        };
        let title = String::from_utf8_lossy(&bytes).trim().to_string();
        (!title.is_empty()).then_some(title)
    }
}

/// Each process with a titled window in the window manager's client list, and the title of
/// its first; `None` when there is no X display to ask.
pub(super) fn titles() -> Option<BTreeMap<u32, String>> {
    with_display(|d| {
        let mut out = BTreeMap::new();
        for w in d.windows()? {
            let (Some(pid), Some(title)) = (d.pid(w), d.title(w)) else { continue };
            out.entry(pid).or_insert(title);
        }
        Some(out)
    })
}

/// The process owning the active window.
pub(super) fn active_pid() -> Option<u32> {
    with_display(|d| {
        let reply = d.conn.get_property(false, d.root, d.atoms.active_window, AtomEnum::WINDOW, 0, 1).ok()?.reply().ok()?;
        let w = reply.value32()?.next().filter(|w| *w != 0);
        d.pid(w?)
    })
}

/// Sends WM_DELETE_WINDOW to each client-list window of `pid`; how many were sent.
pub(super) fn close(pid: u32) -> Option<usize> {
    with_display(|d| {
        let mut asked = 0;
        for w in d.windows()?.into_iter().filter(|w| d.pid(*w) == Some(pid)) {
            let event = ClientMessageEvent::new(32, w, d.atoms.wm_protocols, [d.atoms.wm_delete_window, x11rb::CURRENT_TIME, 0, 0, 0]);
            if d.conn.send_event(false, w, EventMask::NO_EVENT, event).is_ok() {
                asked += 1;
            }
        }
        d.conn.flush().ok()?;
        Some(asked)
    })
}

/// Whether any key that types one of `keysyms` is held now; `None` with no display.
pub(crate) fn any_key_down(keysyms: &[u32]) -> Option<bool> {
    with_display(|d| {
        let keys = d.conn.query_keymap().ok()?.reply().ok()?.keys;
        let down = d.keysyms.iter().any(|(code, syms)| {
            let held = keys[usize::from(*code) / 8] & (1 << (code % 8)) != 0;
            held && syms.iter().any(|s| keysyms.contains(s))
        });
        Some(down)
    })
}

/// The mouse buttons held now, as X numbers them (1 left, 2 middle, 3 right).
pub(crate) fn buttons_down() -> Option<[bool; 3]> {
    with_display(|d| {
        let mask = d.conn.query_pointer(d.root).ok()?.reply().ok()?.mask;
        Some([mask.contains(KeyButMask::BUTTON1), mask.contains(KeyButMask::BUTTON2), mask.contains(KeyButMask::BUTTON3)])
    })
}

/// Moves the pointer by `dx`, `dy` as a relative move through XTEST, which reaches a game as
/// the moves of a real mouse do (Wine reads them as raw input).
pub(crate) fn move_pointer(dx: i32, dy: i32) -> Option<()> {
    let (dx, dy) = (i16::try_from(dx).ok()?, i16::try_from(dy).ok()?);
    with_display(|d| {
        // detail 1: relative to where the pointer is.
        d.conn.xtest_fake_input(MOTION_NOTIFY_EVENT, 1, x11rb::CURRENT_TIME, x11rb::NONE, dx, dy, 0).ok()?;
        d.conn.flush().ok()
    })
}

/// Whether the cursor shows: a game hides it by setting a cursor with no visible pixel, which
/// XFixes reads back. Taken as shown when XFixes is missing.
pub(crate) fn cursor_showing() -> Option<bool> {
    with_display(|d| {
        if !d.xfixes {
            return Some(true);
        }
        let image = d.conn.xfixes_get_cursor_image().ok()?.reply().ok()?;
        // ARGB; a hidden cursor is fully transparent, or one pixel at most.
        let visible = image.width > 1 && image.height > 1 && image.cursor_image.iter().any(|p| p >> 24 != 0);
        Some(visible)
    })
}
