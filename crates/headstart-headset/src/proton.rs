// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use serde::{Deserialize, Serialize};

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct Options {
    pub percent: Option<u32>,
    pub turn_at: u32,
    pub height: u8,
    pub seated: bool,
    pub full_size: bool,
}

/// What the player is told.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub enum State {
    /// Looking for the runtime and the headset.
    Starting,
    /// No program on this PC is set up as its OpenXR runtime.
    NoRuntime,
    /// The runtime finds no headset.
    NoHeadset,
    /// The headset is not worn, or shows something else.
    Resting,
    /// The runtime has not come back from a call for some seconds.
    NotAnswering,
    /// The runtime calls the session visible and has wanted no pictures for some seconds: the link
    /// to the headset dropped, the player quit in the headset, or a menu covers everything. Another
    /// session is tried if it goes on.
    Unseen,
    /// No game has a picture for the headset. The runtime is asked for nothing meanwhile, unless there is
    /// something to say of one that will have none ([`Vr::notices`]).
    Waiting,
    /// A game does, and the headset has not been tracked yet.
    Untracked,
    /// The player is inside this process's picture.
    Inside(u32),
    /// This process's flat picture is on the screen in front of the player: a menu of a game that
    /// goes by the headset, and by no head tracker.
    Flat(u32),
    /// The picture of a game that cannot have the player inside it is on that screen. Its view goes
    /// by a head tracker.
    OnScreen(u32),
    /// This process has no picture for the headset, which says so.
    NoPicture(u32),
    /// The player closed HeadStart in the headset's own menu while a game was in it. It comes back for
    /// the next game.
    Closed,
    /// The runtime, the headset or the graphics card went away, and is looked for again. Says how,
    /// in English.
    Lost(String),
    /// The game has another version of HeadStart loaded, whose picture this one cannot read. Says
    /// what is different, in English.
    OtherVersion(String),
    /// Why there is nothing to see, in English.
    Failed(String),
}

// Steam Link can open its dashboard just after giving the new scene input focus.
// When Steam moves a game out of theater, its game overlay can reopen the
// dashboard immediately after the scene gets focus back.
#[cfg(any(test, all(windows, feature = "proton")))]
#[derive(Default)]
pub(crate) enum Startup {
    #[default]
    Waiting,
    SteamVr,
    Armed(std::time::Instant),
    Resume(std::time::Instant),
    Resuming(std::time::Instant),
    Refocused(std::time::Instant),
    Overlay(std::time::Instant),
    Done,
}

#[cfg(any(test, all(windows, feature = "proton")))]
impl Startup {
    pub(crate) fn begin(&mut self, runtime: &str) {
        if matches!(self, Self::Waiting) && runtime == "SteamVR/OpenXR" {
            *self = Self::SteamVr;
        }
    }

    pub(crate) fn focus_changed(&mut self, focused: bool, visible: bool, now: std::time::Instant) {
        match *self {
            Self::SteamVr if focused => *self = Self::Armed(now),
            Self::Armed(at) if visible => *self = Self::Resume(at),
            Self::Resuming(until) if focused && now < until => {
                *self = Self::Refocused(until.min(now + std::time::Duration::from_millis(200)));
            }
            Self::Refocused(until) if visible => *self = Self::Overlay(until),
            Self::Waiting | Self::SteamVr | Self::Done => {}
            _ => *self = Self::Done,
        }
    }

    pub(crate) fn take(&mut self, now: std::time::Instant) -> bool {
        use std::time::Duration;
        match *self {
            Self::Resume(at) if now.duration_since(at) < Duration::from_millis(400) => {
                *self = Self::Resuming(at + Duration::from_millis(800));
                true
            }
            Self::Overlay(until) => {
                *self = Self::Done;
                now < until
            }
            Self::Resume(_) => {
                *self = Self::Done;
                false
            }
            _ => false,
        }
    }
}

#[test]
fn only_steamvr_losing_focus_at_launch_can_request_resume() {
    use std::time::{Duration, Instant};
    let now = Instant::now();
    let mut startup = Startup::default();
    startup.begin("Other");
    startup.focus_changed(false, true, now);
    assert!(!startup.take(now));
    startup.begin("SteamVR/OpenXR");
    startup.focus_changed(true, false, now);
    assert!(!startup.take(now));
    startup.focus_changed(false, true, now);
    assert!(startup.take(now + Duration::from_millis(150)));
    startup.focus_changed(false, true, now);
    assert!(!startup.take(now + Duration::from_millis(300)));

    let mut later = Startup::default();
    later.begin("SteamVR/OpenXR");
    later.focus_changed(true, false, now);
    later.focus_changed(false, true, now);
    assert!(!later.take(now + Duration::from_secs(1)));

    let mut regained = Startup::default();
    regained.begin("SteamVR/OpenXR");
    regained.focus_changed(true, false, now);
    regained.focus_changed(false, true, now);
    regained.focus_changed(true, false, now);
    assert!(!regained.take(now));
}

#[test]
fn deep_rock_game_overlay_can_reopen_the_dashboard_during_startup() {
    use std::time::{Duration, Instant};
    let start = Instant::now();
    let at = |ms| start + Duration::from_millis(ms);
    for (regain, loss, expected) in [(267, 334, true), (267, 500, false), (750, 810, false), (900, 950, false)] {
        let mut startup = Startup::default();
        startup.begin("SteamVR/OpenXR");
        startup.focus_changed(true, false, start);
        startup.focus_changed(false, true, at(100));
        assert!(startup.take(at(130)));
        assert!(!startup.take(at(180)));
        startup.focus_changed(true, false, at(regain));
        startup.focus_changed(false, true, at(loss));
        assert_eq!(startup.take(at(loss + 20)), expected);
        startup.focus_changed(true, false, at(loss + 40));
        startup.focus_changed(false, true, at(loss + 60));
        assert!(!startup.take(at(loss + 80)));
    }
}
