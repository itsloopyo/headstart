// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The VR settings, and the key that jumps between VR and flat while a game is played. `headset`
//! is what shows the games.

use serde::{Deserialize, Serialize};

/// The key a fresh settings file has.
pub const DEFAULT_KEY: &str = "Home, Ctrl+Shift+V";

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

    /// Whether a headset can show the game in front. Finding out reads the game's files and modules, so it is done once for
    /// a game whose answer is settled, and only now and then for another.
    #[derive(Default)]
    pub(super) struct Found(Option<(u32, InVr, Instant)>);

    impl Found {
        pub(super) fn draws(&mut self, pid: u32, now: Instant, ask: impl FnOnce(u32) -> InVr) -> bool {
            if let Some((p, draws, at)) = self.0 {
                if p == pid && (draws.settled || now.duration_since(at) < ASK_AGAIN) {
                    return draws.works;
                }
            }
            let draws = ask(pid);
            self.0 = Some((pid, draws, now));
            draws.works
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
                let mut draws_in_vr = |pid: u32| {
                    found.draws(pid, Instant::now(), |pid| {
                        games::draws_in_vr(&app, pid).unwrap_or_else(|e| {
                            applog::line_when_changed(&format!("vr key {pid}"), &format!("vr: its key is not heard in process {pid}, which could not be read: {e}"));
                            InVr { works: false, settled: false }
                        })
                    })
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
    fn a_package_is_asked_now_and_then_whether_it_draws_for_a_headset_and_another_game_once() {
        let mut found = Found::default();
        let start = Instant::now();
        let asked_too_soon = |_| -> InVr { panic!("the game's files are read again") };
        let so_far = |works| move |_| InVr { works, settled: false };
        assert!(!found.draws(7, start, so_far(false)));
        assert!(!found.draws(7, start + ASK_AGAIN / 2, asked_too_soon));
        assert!(found.draws(7, start + ASK_AGAIN, so_far(true)));
        assert!(!found.draws(7, start + ASK_AGAIN * 2, so_far(false)), "its driver cannot after all");
        for (pid, works) in [(8, true), (9, false)] {
            assert_eq!(found.draws(pid, start, |_| InVr { works, settled: true }), works);
            assert_eq!(found.draws(pid, start + ASK_AGAIN * 50, asked_too_soon), works, "another game is asked once");
        }
    }

    #[test]
    fn the_key_is_heard_in_a_game_headstart_is_in_once_vr_has_been_turned_on() {
        const GAME: u32 = 77;
        let app = auto_app();
        let set = |setting| app.change_settings(&Edit::Set { setting }).map(|_| ()).unwrap();
        app.relays.lock().insert(GAME, Relay { port: 4243, file: std::env::temp_dir().join("headstart-vr-key.ini"), smoothing: None });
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
