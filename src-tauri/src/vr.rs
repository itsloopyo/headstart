// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The VR settings, and the key that jumps between VR and flat while a game is played. `headset`
//! is what shows the games.

pub use headstart_headset::DEFAULT_TURN_AT;
use serde::{Deserialize, Serialize};

/// The key a fresh settings file has.
pub const DEFAULT_KEY: &str = "Home, Ctrl+Shift+V";

/// How large each eye's picture may be drawn, in percent of the width and height the headset asks for.
pub const RESOLUTION_RANGE: std::ops::RangeInclusive<i64> = 50..=100;
pub const DEFAULT_RESOLUTION: u32 = 100;

/// How many degrees to either side of straight ahead the aim may go before the view turns with it.
pub const TURN_AT_RANGE: std::ops::RangeInclusive<i64> = 0..=60;

/// How many centimetres above the game's camera the player may look from.
pub const HEIGHT_RANGE: std::ops::RangeInclusive<i64> = 0..=30;

/// How games come into the headset.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Mode {
    /// The player is inside the game, through OpenXR.
    #[default]
    Inside,
    /// The game is on a screen, through SteamVR.
    Screen,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct Vr {
    pub enabled: bool,
    pub mode: Mode,
    /// Whether a headset showing a game on a screen is player one's head tracker.
    pub headset_tracking: bool,
    /// How large each eye's picture is with the player inside the game, in `RESOLUTION_RANGE`.
    pub resolution: u32,
    /// HeadStart picks the size in place of `resolution`.
    pub automatic_resolution: bool,
    /// How far the aim goes to a side inside the game before the view turns, in `TURN_AT_RANGE`.
    pub turn_at: u32,
    /// How much higher the player looks from inside a game they are on foot in, in `HEIGHT_RANGE`.
    pub height: u8,
}

#[cfg(windows)]
pub use key::watch;

#[cfg(windows)]
mod key {
    use std::time::{Duration, Instant};

    use headstart_core::prefs::codec::Binding;
    use headstart_core::process;
    use tauri::{AppHandle, Emitter, Manager};

    use crate::recenter::{self, os, Edges};
    use crate::settings::{Edit, Setting};
    use crate::games::InVr;
    use crate::{app_settings, applog, games, App};

    /// How often the key is read while a game is in front, about core's hotkey poller's rate.
    const KEY_POLL: Duration = Duration::from_millis(10);
    /// How often a game is looked for while none is.
    const IDLE_POLL: Duration = Duration::from_millis(250);
    /// How often a game whose answer may change is asked again.
    pub(super) const ASK_AGAIN: Duration = Duration::from_secs(3);

    /// The key's text and whether VR is on, while a press is to be taken: the game in front is one
    /// HeadStart is in and can show in a headset, and the player has turned VR on before. Someone with
    /// no headset would otherwise turn it on by a slip in the middle of a game.
    pub(super) fn listens(state: &App, front: Option<u32>, draws_in_vr: impl FnOnce(u32) -> bool) -> Option<(String, bool)> {
        let front = front.filter(|pid| state.relays.lock().contains_key(pid))?;
        // An unreadable settings.toml has no key until it is answered.
        let key = state.settings_with(|f| f.vr_tried().then(|| (f.vr_key().to_string(), f.vr().enabled))).ok().flatten()?;
        draws_in_vr(front).then_some(key)
    }

    /// Whether a headset can show the game in front. What game it is takes its files and modules to find out, so that is done
    /// once for each process. What its package says is a few lines of its log, read now and then.
    #[derive(Default)]
    pub(super) struct Found {
        game: Option<(u32, InVr)>,
        said: Option<(u32, bool, Instant)>,
    }

    impl Found {
        /// `identify` answers None where it could not be found out, which is tried again as often as a package is asked.
        pub(super) fn draws(&mut self, pid: u32, now: Instant, identify: impl FnOnce(u32) -> Option<InVr>, ask: impl FnOnce(u32) -> bool) -> bool {
            self.game = self.game.filter(|(p, _)| *p == pid);
            self.said = self.said.filter(|(p, _, _)| *p == pid);
            if let Some((_, InVr::Settled(works))) = self.game {
                return works;
            }
            if let Some((_, said, _)) = self.said.filter(|(_, _, at)| now.duration_since(*at) < ASK_AGAIN) {
                return said;
            }
            let game = self.game.map(|(_, game)| game).or_else(|| identify(pid));
            self.game = game.map(|game| (pid, game));
            let works = match game {
                Some(InVr::Settled(works)) => return works,
                Some(InVr::AskPackage) => ask(pid),
                None => false,
            };
            self.said = Some((pid, works, now));
            works
        }
    }

    /// Reads the key for as long as HeadStart runs.
    pub fn watch(app: AppHandle) {
        std::thread::Builder::new()
            .name("vr-key".into())
            .spawn(move || {
                let mut edges = Edges::default();
                let mut parsed: Option<(String, Vec<Binding>)> = None;
                let mut found = Found::default();
                let unread = |pid: u32, e: String| {
                    applog::line_when_changed(&format!("vr key {pid}"), &format!("vr: its key is not heard in process {pid}, which could not be read: {e}"));
                };
                let mut draws_in_vr = |pid: u32| {
                    let identify = |pid| games::in_vr(&app, pid).map_err(|e| unread(pid, e)).ok();
                    let ask = |pid| games::package_draws_in_vr(&app.state::<App>(), pid).unwrap_or_else(|e| {
                        unread(pid, e);
                        false
                    });
                    found.draws(pid, Instant::now(), identify, ask)
                };
                loop {
                    std::thread::sleep(KEY_POLL);
                    let Some((text, on)) = listens(&app.state::<App>(), process::foreground_pid(), &mut draws_in_vr) else {
                        // Fresh edges keep a key held as the game comes to the front from firing.
                        edges = Edges::default();
                        std::thread::sleep(IDLE_POLL);
                        continue;
                    };
                    if parsed.as_ref().is_none_or(|(t, _)| *t != text) {
                        let bindings = recenter::parse(&text).expect("settings.toml holds the key's canonical text");
                        parsed = Some((text, bindings));
                    }
                    let (_, bindings) = parsed.as_ref().expect("it was parsed above");
                    if edges.poll(bindings, os::is_down, os::held(), true) {
                        turn(&app, !on);
                    }
                }
            })
            .expect("spawning the VR key thread");
    }

    fn turn(app: &AppHandle, on: bool) {
        let way = if on { "on" } else { "off" };
        let told = match app_settings::changed(app, &Edit::Set { setting: Setting::VrEnabled(on) }) {
            Ok(_) => {
                applog::line(&format!("vr: turned {way} by its key"));
                app.emit("settings-changed", ())
            }
            Err(e) => {
                applog::line(&format!("vr: the key could not turn it {way}: {}", e.message));
                app.emit("settings-refused", e)
            }
        };
        if let Err(e) = told {
            applog::line(&format!("telling HeadStart's window the settings changed: {e}"));
        }
    }
}

#[cfg(all(test, windows))]
mod tests {
    use std::time::Instant;

    use super::key::{listens, Found, ASK_AGAIN};
    use super::DEFAULT_KEY;
    use crate::games::InVr;
    use crate::relays::Relay;
    use crate::settings::{Edit, Setting};
    use crate::testing::auto_app;

    #[test]
    fn a_game_is_looked_into_once_and_its_package_is_asked_now_and_then() {
        let mut found = Found::default();
        let start = Instant::now();
        let known = |_| -> Option<InVr> { panic!("the game's files are read again") };
        let too_soon = |_| -> bool { panic!("the package is asked") };
        assert!(!found.draws(7, start, |_| Some(InVr::AskPackage), |_| false));
        assert!(!found.draws(7, start + ASK_AGAIN / 2, known, too_soon));
        assert!(found.draws(7, start + ASK_AGAIN, known, |_| true));
        assert!(!found.draws(7, start + ASK_AGAIN * 2, known, |_| false), "its driver cannot after all");
        for (pid, works) in [(8, true), (9, false)] {
            assert_eq!(found.draws(pid, start, |_| Some(InVr::Settled(works)), too_soon), works);
            assert_eq!(found.draws(pid, start + ASK_AGAIN * 50, known, too_soon), works);
        }
        // One that could not be read is tried again, and not at every look.
        assert!(!found.draws(10, start, |_| None, too_soon));
        assert!(!found.draws(10, start + ASK_AGAIN / 2, known, too_soon));
        assert!(found.draws(10, start + ASK_AGAIN, |_| Some(InVr::Settled(true)), too_soon));
        // Its no is not another game's.
        assert!(!found.draws(11, start, |_| None, too_soon));
        assert!(found.draws(12, start + ASK_AGAIN / 2, |_| Some(InVr::Settled(true)), too_soon));
    }

    #[test]
    fn the_key_is_heard_in_a_game_headstart_is_in_once_vr_has_been_turned_on() {
        const GAME: u32 = 77;
        let app = auto_app();
        let set = |setting| app.change_settings(&Edit::Set { setting }).map(|_| ()).unwrap();
        app.relays.lock().insert(GAME, Relay { port: 4243, file: std::env::temp_dir().join("headstart-vr-key.ini"), smoothing: None, vr_full_size: false, seated: false });
        let hears = |front| listens(&app, front, |_| true);
        let unread = |_| -> bool { panic!("the game is not looked into while the key does nothing") };
        assert_eq!(listens(&app, Some(GAME), unread), None, "VR was never turned on");
        set(Setting::VrEnabled(true));
        assert_eq!(hears(Some(GAME)), Some((DEFAULT_KEY.to_string(), true)));
        assert_eq!(listens(&app, Some(GAME), |pid| pid != GAME), None, "a game no headset can show");
        assert_eq!(listens(&app, Some(GAME + 1), unread), None, "another program is in front");
        assert_eq!(hears(None), None);
        set(Setting::VrEnabled(false));
        set(Setting::VrKey("F9".into()));
        assert_eq!(hears(Some(GAME)), Some(("F9".to_string(), false)), "and it turns VR on again");
    }
}
