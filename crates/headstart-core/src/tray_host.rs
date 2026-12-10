// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Whether the desktop shows tray icons. libayatana-appindicator hands its icon to a
//! StatusNotifierWatcher on the session bus (KDE, Cinnamon, XFCE, GNOME with the AppIndicator
//! extension), and without one falls back to an XEmbed tray (i3bar, older panels), which works only
//! when GTK draws through X11. Stock GNOME has neither, and there an icon is made that nobody sees:
//! hidden to it, the window could not come back.

use std::process::{Command, Stdio};

use x11rb::protocol::xproto::ConnectionExt;

/// Whether a StatusNotifierWatcher or an XEmbed tray GTK can use is there now; None when that
/// cannot be found out (no gdbus, a bus or X server that does not answer).
pub fn shown() -> Option<bool> {
    let watcher = status_notifier_watcher();
    if watcher == Some(true) {
        return Some(true);
    }
    let xembed = if gtk_on_x11() { xembed_tray() } else { Some(false) };
    match (watcher, xembed) {
        (_, Some(true)) => Some(true),
        (Some(false), Some(false)) => Some(false),
        _ => None,
    }
}

/// Whether GTK draws this process's windows through X11. libayatana-appindicator's XEmbed
/// fallback is GTK's X11 status icon, which a Wayland GTK cannot show.
fn gtk_on_x11() -> bool {
    backend_is_x11(std::env::var("GDK_BACKEND").ok().as_deref(), std::env::var_os("WAYLAND_DISPLAY").is_some_and(|d| !d.is_empty()))
}

/// The backend GDK 3 opens: each GDK_BACKEND entry in turn, the first that opens (Wayland only
/// with a Wayland display; `*` is Wayland if it opens, else X11); with none set, `*`. X11 is
/// taken to open: this is asked only of a process that has a window.
fn backend_is_x11(gdk_backend: Option<&str>, wayland_display: bool) -> bool {
    let wanted = gdk_backend.filter(|b| !b.trim().is_empty()).unwrap_or("*");
    for entry in wanted.split(',').map(str::trim) {
        match entry {
            "wayland" if wayland_display => return false,
            "x11" => return true,
            "*" => return !wayland_display,
            _ => {}
        }
    }
    !wayland_display
}

/// Asks the session bus whether org.kde.StatusNotifierWatcher has an owner, with gdbus: GLib's,
/// in glib2 on Fedora and libglib2.0-bin on Debian and Ubuntu (which the .deb depends on).
fn status_notifier_watcher() -> Option<bool> {
    let out = Command::new("gdbus")
        .args([
            "call",
            "--session",
            "--timeout=2",
            "--dest=org.freedesktop.DBus",
            "--object-path=/org/freedesktop/DBus",
            "--method=org.freedesktop.DBus.NameHasOwner",
            "org.kde.StatusNotifierWatcher",
        ])
        .stdin(Stdio::null())
        .stderr(Stdio::null())
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    parse_has_owner(&String::from_utf8_lossy(&out.stdout))
}

/// gdbus prints a boolean reply as `(true,)` or `(false,)`.
fn parse_has_owner(said: &str) -> Option<bool> {
    match said.trim() {
        "(true,)" => Some(true),
        "(false,)" => Some(false),
        _ => None,
    }
}

/// Whether an X11 tray owns `_NET_SYSTEM_TRAY_S<screen>`, as the XEmbed system tray spec has it.
fn xembed_tray() -> Option<bool> {
    std::env::var_os("DISPLAY")?;
    let (conn, screen) = x11rb::connect(None).ok()?;
    let name = format!("_NET_SYSTEM_TRAY_S{screen}");
    let atom = conn.intern_atom(false, name.as_bytes()).ok()?.reply().ok()?.atom;
    let owner = conn.get_selection_owner(atom).ok()?.reply().ok()?.owner;
    Some(owner != x11rb::NONE)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_gdbus_s_answer() {
        assert_eq!(parse_has_owner("(true,)\n"), Some(true));
        assert_eq!(parse_has_owner("(false,)"), Some(false));
        assert_eq!(parse_has_owner("Error: no bus"), None);
    }

    #[test]
    fn picks_gtk_s_backend_as_gdk_does() {
        assert!(backend_is_x11(None, false));
        assert!(!backend_is_x11(None, true));
        assert!(backend_is_x11(Some("x11"), true));
        assert!(!backend_is_x11(Some("wayland,x11"), true));
        assert!(backend_is_x11(Some("wayland,x11"), false), "no Wayland display: GDK goes on to X11");
        assert!(backend_is_x11(Some("x11,wayland"), true));
        assert!(!backend_is_x11(Some("*"), true));
        assert!(backend_is_x11(Some("*"), false));
        assert!(!backend_is_x11(Some(""), true));
        assert!(!backend_is_x11(Some("x11foo"), true));
    }
}
