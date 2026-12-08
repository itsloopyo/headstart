// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Mouse look for a game no backend can load into: the head's yaw and pitch become
//! relative mouse movement, the way generic-freelook-headtracking does it. The game turns
//! its own camera, so the aim turns with it.
//!
//! Each new pose is mapped to the angle the view should be at, and the counts still owed to
//! reach that angle are sent. The pose is turned as it comes: it is the one the games get,
//! smoothed already where the player asked for smoothing, so it is not filtered again here. Only what was sent is counted, so rounding to
//! whole counts never drifts, and a head back at centre brings the view back to where it
//! started.

use serde::{Deserialize, Serialize};

/// A pose older than this is not acted on: the tracker has lost the face.
pub const STALE_MS: u128 = 250;

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Tuning {
    /// Mouse counts that turn the game's view one degree. It depends on the game and on
    /// its mouse sensitivity, so it is set per game.
    pub counts_per_degree: f64,
    pub invert_yaw: bool,
    pub invert_pitch: bool,
    /// Send nothing while the game shows a mouse cursor (a menu, a map).
    pub pause_on_cursor: bool,
}

impl Default for Tuning {
    fn default() -> Self {
        Tuning { counts_per_degree: 40.0, invert_yaw: false, invert_pitch: false, pause_on_cursor: true }
    }
}

/// Turns poses into the mouse counts to send.
#[derive(Debug, Clone)]
pub struct Freelook {
    tuning: Tuning,
    /// Degrees of view already sent as counts.
    sent_yaw: f64,
    sent_pitch: f64,
    /// Degrees added to the pose's turn: where the view was when the tracker last recentered,
    /// less where the pose then put it.
    offset_yaw: f64,
    offset_pitch: f64,
}

impl Freelook {
    pub fn new(tuning: Tuning) -> Self {
        Freelook { tuning, sent_yaw: 0.0, sent_pitch: 0.0, offset_yaw: 0.0, offset_pitch: 0.0 }
    }

    fn turn(&self, yaw: f64, pitch: f64) -> (f64, f64) {
        let sign = |invert: bool| if invert { -1.0 } else { 1.0 };
        (yaw * sign(self.tuning.invert_yaw), pitch * sign(self.tuning.invert_pitch))
    }

    /// The counts that take the view to where the head in this pose puts it.
    pub fn step(&mut self, yaw: f64, pitch: f64) -> (i32, i32) {
        let (yaw, pitch) = self.turn(yaw, pitch);
        self.toward(yaw + self.offset_yaw, pitch + self.offset_pitch)
    }

    /// The tracker recentered and this is its first pose since: the view stays where it is,
    /// and the head's turn counts from here. `back` still undoes everything sent.
    pub fn recentered(&mut self, yaw: f64, pitch: f64) {
        let (yaw, pitch) = self.turn(yaw, pitch);
        self.offset_yaw = self.sent_yaw - yaw;
        self.offset_pitch = self.sent_pitch - pitch;
    }

    /// The counts that undo everything sent, putting the view back where it started.
    pub fn back(&mut self) -> (i32, i32) {
        self.toward(0.0, 0.0)
    }

    /// Yaw right and pitch up are positive, as every backend reads the OpenTrack packet
    /// (a test pose of pitch 10 tilts a Unity view up). A relative mouse move is positive to
    /// the right and down, so looking up sends a negative dy.
    fn toward(&mut self, yaw: f64, pitch: f64) -> (i32, i32) {
        // Held to what one mouse move can carry, so the sum counts what is really sent.
        const MOST: f64 = i32::MAX as f64;
        let k = self.tuning.counts_per_degree;
        let dx = ((yaw - self.sent_yaw) * k).round().clamp(-MOST, MOST);
        let up = ((pitch - self.sent_pitch) * k).round().clamp(-MOST, MOST);
        self.sent_yaw += dx / k;
        self.sent_pitch += up / k;
        (dx as i32, -up as i32)
    }
}

#[cfg(windows)]
pub mod os {
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{SendInput, INPUT, INPUT_0, INPUT_MOUSE, MOUSEEVENTF_MOVE, MOUSEINPUT};
    use windows_sys::Win32::UI::WindowsAndMessaging::{GetCursorInfo, CURSORINFO, CURSOR_SHOWING};

    use crate::Error;

    /// Moves the mouse by `dx`, `dy` counts, as a relative move the game reads like a real one.
    pub fn send_mouse(dx: i32, dy: i32) -> Result<(), Error> {
        if dx == 0 && dy == 0 {
            return Ok(());
        }
        let input = INPUT {
            r#type: INPUT_MOUSE,
            Anonymous: INPUT_0 {
                mi: MOUSEINPUT { dx, dy, mouseData: 0, dwFlags: MOUSEEVENTF_MOVE, time: 0, dwExtraInfo: 0 },
            },
        };
        if unsafe { SendInput(1, &input, std::mem::size_of::<INPUT>() as i32) } != 1 {
            return Err(Error::Os { what: "SendInput".into(), source: std::io::Error::last_os_error() });
        }
        Ok(())
    }

    /// Whether the mouse cursor is shown.
    pub fn cursor_showing() -> Result<bool, Error> {
        let mut info: CURSORINFO = unsafe { std::mem::zeroed() };
        info.cbSize = std::mem::size_of::<CURSORINFO>() as u32;
        if unsafe { GetCursorInfo(&mut info) } == 0 {
            return Err(Error::Os { what: "GetCursorInfo".into(), source: std::io::Error::last_os_error() });
        }
        Ok(info.flags & CURSOR_SHOWING != 0)
    }
}

#[cfg(target_os = "linux")]
pub mod os {
    use crate::process::x11;
    use crate::Error;

    fn no_display(what: &str) -> Error {
        Error::Os { what: what.into(), source: std::io::Error::other("no X display to reach (mouse look needs X11 or XWayland)") }
    }

    /// Moves the mouse by `dx`, `dy` counts, through XTEST, as a relative move the game reads
    /// like a real one.
    pub fn send_mouse(dx: i32, dy: i32) -> Result<(), Error> {
        if dx == 0 && dy == 0 {
            return Ok(());
        }
        x11::move_pointer(dx, dy).ok_or_else(|| no_display("XTestFakeInput"))
    }

    /// Whether the mouse cursor is shown.
    pub fn cursor_showing() -> Result<bool, Error> {
        x11::cursor_showing().ok_or_else(|| no_display("XFixesGetCursorImage"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn freelook() -> Freelook {
        Freelook::new(Tuning::default())
    }

    #[test]
    fn a_turn_and_back_sends_counts_that_sum_to_nothing() {
        let mut f = freelook();
        let mut x = 0;
        let mut y = 0;
        for i in 0..200 {
            let a = (i as f64 / 10.0).sin() * 30.0;
            let (dx, dy) = f.step(a, -a / 3.0);
            x += dx;
            y += dy;
        }
        for _ in 0..600 {
            let (dx, dy) = f.step(0.0, 0.0);
            x += dx;
            y += dy;
        }
        assert_eq!((x, y), (0, 0));
    }

    #[test]
    fn a_pose_far_past_any_head_does_not_spoil_what_was_sent() {
        let mut f = freelook();
        assert_eq!(f.step(1e307, -1e307), (i32::MAX, i32::MAX));
        let mut x = i32::MAX as i64;
        let mut y = i32::MAX as i64;
        for _ in 0..3 {
            let (dx, dy) = f.step(0.0, 0.0);
            x += dx as i64;
            y += dy as i64;
        }
        assert_eq!((x, y), (0, 0));
        assert_eq!(f.step(10.5, -2.5), (420, 100));
    }

    #[test]
    fn rounding_never_drifts() {
        let mut f = Freelook::new(Tuning { counts_per_degree: 3.3, ..Tuning::default() });
        let mut x = 0;
        for i in 1..=1000 {
            x += f.step(0.5 + i as f64 * 0.0137, 0.0).0;
        }
        let target = (f.sent_yaw * 3.3).round() as i32;
        assert_eq!(x, target);
        let (bx, _) = f.back();
        assert_eq!(x + bx, 0);
    }

    #[test]
    fn inverting_flips_the_direction() {
        let mut plain = freelook();
        let mut inverted = Freelook::new(Tuning { invert_yaw: true, invert_pitch: true, ..Tuning::default() });
        let (dx, dy) = plain.step(10.0, 5.0);
        assert!(dx > 0 && dy < 0, "head right and up move the mouse right and up: {dx}, {dy}");
        assert_eq!(inverted.step(10.0, 5.0), (-dx, -dy));
    }

    #[test]
    fn a_recenter_keeps_the_view_and_back_still_undoes_every_count() {
        let mut f = freelook();
        let (x0, y0) = f.step(20.0, 5.0);
        f.recentered(0.0, 0.0);
        assert_eq!(f.step(0.0, 0.0), (0, 0), "the recenter's own step sends nothing");
        let (x1, y1) = f.step(2.5, 0.0);
        assert_eq!((x1, y1), (100, 0), "turns from where the view was");
        let (bx, by) = f.back();
        assert_eq!((x0 + x1 + bx, y0 + y1 + by), (0, 0));
    }

    #[test]
    fn a_pose_is_turned_at_once_without_a_lag_of_its_own() {
        let mut f = freelook();
        let (dx, dy) = f.step(10.5, -2.5);
        assert_eq!((dx, dy), (420, 100));
        assert_eq!(f.step(10.5, -2.5), (0, 0));
    }
}
