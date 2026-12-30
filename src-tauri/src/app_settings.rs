// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's settings while it runs: the copy every command reads, the one path a change
//! takes, and what the tracker, Auto head tracking and the webcam do when a setting changes.

use headstart_core::locale::Msg;
use headstart_core::msg;
use serde::Serialize;
use tauri::{AppHandle, Manager, State};

use crate::settings::{self, ChangeError, Edit, LoadError, Setting};
use crate::{applog, language, tray, webcam, App};

/// Headstart's settings, or why settings.toml could not be read. Until it reads, nothing runs:
/// no tracker port, no Auto head tracking, no loading into games, and every command but the error
/// screen's refuses.
#[allow(clippy::large_enum_variant, reason = "one slot for the whole app, held in place")]
pub enum SettingsSlot {
    Ready(settings::Store),
    Unreadable(LoadError),
}

impl SettingsSlot {
    /// Has the games read these 3D settings: after settings.toml was read, which may have been
    /// edited by hand. A change made here writes them itself (`settings::Store::change`).
    pub fn write_stereo(&mut self) {
        let SettingsSlot::Ready(store) = self else { return };
        if let Err(e) = store.write_stereo() {
            applog::line(&format!("games do not have the 3D settings: {e}"));
        }
    }
}

const SETTINGS_UNREAD: &str = "HeadStart could not read its settings, so it does nothing until settings.toml is fixed or moved aside";

/// A settings change that was not made, for the page.
#[derive(Debug, Clone, Serialize)]
pub struct SettingsFailure {
    /// The file was edited by hand since Headstart read it, so the page offers to load it.
    pub changed_outside: bool,
    pub message: Msg,
}

impl From<ChangeError> for SettingsFailure {
    fn from(e: ChangeError) -> Self {
        match e {
            ChangeError::Changed { .. } => SettingsFailure { changed_outside: true, message: msg!("error.settings_changed") },
            e => e.to_string().into(),
        }
    }
}

impl From<String> for SettingsFailure {
    fn from(message: String) -> Self {
        SettingsFailure { changed_outside: false, message: message.into() }
    }
}

/// What the page shows of Headstart's settings, or the error screen's problem.
#[derive(Debug, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum SettingsState {
    Ready { view: Box<settings::View> },
    /// `language` is the system's, since the player's choice cannot be read.
    Unreadable { problem: LoadError, message: String, language: String },
}

impl App {
    /// Reads from the settings, or refuses while settings.toml could not be read.
    pub fn settings_with<R>(&self, f: impl FnOnce(&settings::File) -> R) -> Result<R, String> {
        match &*self.settings.lock() {
            SettingsSlot::Ready(store) => Ok(f(store.file())),
            SettingsSlot::Unreadable(_) => Err(SETTINGS_UNREAD.into()),
        }
    }

    /// Refuses while settings.toml could not be read.
    pub fn ready(&self) -> Result<(), String> {
        self.settings_with(|_| ())
    }

    /// Swaps in what `load` reads. The settings lock is held across the read, so no change
    /// writes between the read and the swap.
    fn reload_with(&self, load: impl FnOnce() -> SettingsSlot) {
        let mut held = self.settings.lock();
        *held = load();
        held.write_stereo();
        language::follow(&held);
    }

    /// The one path every settings change takes. The settings lock is held from reading the
    /// file again to swapping the new copy in, so two changes at once both land; on any
    /// error the file and the copy here are as they were.
    pub fn change_settings(&self, edit: &Edit) -> Result<settings::File, SettingsFailure> {
        let file = {
            let mut slot = self.settings.lock();
            let SettingsSlot::Ready(store) = &mut *slot else { return Err(SETTINGS_UNREAD.to_string().into()) };
            store.change(edit)?;
            let file = store.file().clone();
            language::follow(&slot);
            file
        };
        if matches!(edit, Edit::Set { setting: Setting::VrEnabled(false) }) {
            self.headset.lock().turned_off();
        }
        Ok(file)
    }

    fn settings_state(&self) -> SettingsState {
        match &*self.settings.lock() {
            SettingsSlot::Ready(store) => SettingsState::Ready { view: Box::new(store.view()) },
            SettingsSlot::Unreadable(problem) => SettingsState::Unreadable { problem: problem.clone(), message: problem.to_string(), language: language::code(None) },
        }
    }
}

#[tauri::command]
pub fn settings_state(state: State<'_, App>) -> SettingsState {
    state.settings_state()
}

/// Changes one Headstart setting, then does what the change asks for: a new tracker port
/// moves the tracker and the webcam to it, Auto head tracking looks at the tracker's port again, the
/// webcam's tuning reaches a running session, and a running session starts again on a new
/// port to send to.
#[tauri::command]
pub async fn change_settings(app: AppHandle, edit: Edit) -> Result<settings::View, SettingsFailure> {
    tauri::async_runtime::spawn_blocking(move || changed(&app, &edit)).await.map_err(|e| SettingsFailure::from(e.to_string()))?
}

/// Makes one change and does what it asks for. Returns the settings as they then are.
pub fn changed(app: &AppHandle, edit: &Edit) -> Result<settings::View, SettingsFailure> {
    let state = app.state::<App>();
    state.change_settings(edit)?;
    let auto = matches!(edit, Edit::Set { setting: Setting::AutoMode(_) });
    follow_settings(app, edit.touches_tracker_port(), auto, edit.touches_webcam_tuning())?;
    if edit.touches_webcam_send_port() {
        webcam::retarget(app).map_err(String::from)?;
        webcam::open_port_for_webcam(&state);
    }
    if edit.touches_tracker_smoothing() {
        state.reconcile();
    }
    match state.settings_state() {
        SettingsState::Ready { view } => Ok(*view),
        SettingsState::Unreadable { message, .. } => Err(message.into()),
    }
}

/// Brings the tracker, Auto head tracking and the webcam in line with the settings as they are now.
/// It reads them afresh rather than taking the copy a change made, so when two changes race
/// the last one here applies the newer settings. Settings that do not read stop the
/// tracker, mouse look and the webcam.
fn follow_settings(app: &AppHandle, port: bool, auto: bool, tuning: bool) -> Result<(), String> {
    let state = app.state::<App>();
    let Ok(file) = state.settings_with(Clone::clone) else {
        let looking = state.mouse_look.lock().take();
        drop(looking);
        let webcam_ran = state.webcam.lock().as_ref().is_some_and(|r| r.running());
        webcam::end(&state);
        if webcam_ran {
            crate::applog::line("stopped the webcam: settings.toml does not read");
        }
        state.reconcile();
        tray::refresh(app);
        return Ok(());
    };
    if port {
        // The old receiver lets go of its port before the new one binds, so setting the same
        // port again works.
        state.reopen(|t| t.port = file.tracker_port());
        let sent = state.webcam.lock().as_ref().filter(|r| r.running()).map(|r| r.send_port());
        let wanted = file.webcam().send_port;
        if sent.is_some_and(|sent| webcam::restarts_for(sent, wanted)) {
            webcam::retarget(app)?;
            if sent != Some(wanted) {
                webcam::open_port_for_webcam(&state);
            }
        }
    }
    if auto {
        state.retry_ports();
    }
    if tuning {
        webcam::retune(&state, &file);
        // Read again: the port and the webcam took a while, and a later change may have been made.
        state.settings_with(|now| state.shaping.follow(now))?;
    }
    tray::refresh(app);
    Ok(())
}

pub fn slot(loaded: Result<settings::Store, LoadError>) -> SettingsSlot {
    match loaded {
        Ok(store) => SettingsSlot::Ready(store),
        Err(e) => SettingsSlot::Unreadable(e),
    }
}

/// Loads settings.toml again, as Headstart's start does, and starts or stops everything to
/// match: the error screen's Try again, and Load it after a hand edit.
#[tauri::command]
pub async fn reload_settings(app: AppHandle) -> Result<SettingsState, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        state.reload_with(|| slot(settings::load()));
        follow_settings(&app, true, true, true)?;
        Ok(state.settings_state())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The error screen's Start with defaults: moves the file that does not read aside as
/// `<its name>.unreadable-<local date and time>` and loads again without it. The file is
/// read once more first, in case it was fixed while the screen showed.
#[tauri::command]
pub async fn settings_start_with_defaults(app: AppHandle) -> Result<SettingsState, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        {
            let mut held = state.settings.lock();
            if let SettingsSlot::Ready(_) = &*held {
                return Err("HeadStart read its settings, so there is nothing to move aside".to_string());
            }
            *held = match settings::load() {
                Ok(store) => SettingsSlot::Ready(store),
                Err(problem) => {
                    settings::move_aside(&problem, &local_stamp())?;
                    slot(settings::load())
                }
            };
            held.write_stereo();
            language::follow(&held);
        }
        follow_settings(&app, true, true, true)?;
        Ok(state.settings_state())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// This PC's local date and time as `YYYYMMDD-HHMMSS`.
fn local_stamp() -> String {
    let t = crate::clock::now();
    format!("{:04}{:02}{:02}-{:02}{:02}{:02}", t.year, t.month, t.day, t.hour, t.minute, t.second)
}

#[cfg(test)]
mod tests {
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Arc;
    use std::time::Duration;

    use super::*;
    use crate::testing::auto_app;

    #[test]
    fn a_reload_reads_the_file_only_once_it_holds_the_settings_lock() {
        let app = Arc::new(auto_app());
        let read = Arc::new(AtomicBool::new(false));
        let held = app.settings.lock();
        let reload = {
            let (app, read) = (app.clone(), read.clone());
            std::thread::spawn(move || {
                app.reload_with(|| {
                    read.store(true, Ordering::SeqCst);
                    SettingsSlot::Unreadable(LoadError::Newer { path: "settings.toml".into(), version: 99 })
                })
            })
        };
        std::thread::sleep(Duration::from_millis(200));
        assert!(!read.load(Ordering::SeqCst), "the file was read before the lock was held");
        drop(held);
        reload.join().unwrap();
        assert!(read.load(Ordering::SeqCst));
        assert!(app.ready().is_err());
    }

    #[test]
    fn a_hand_edit_of_the_3d_settings_reaches_the_games_as_it_is_loaded() {
        let app = auto_app();
        let SettingsState::Ready { view } = app.settings_state() else { panic!("the settings read") };
        let path = std::path::PathBuf::from(&view.path);
        std::fs::write(&path, format!("version = {}\n\n[stereo]\nenabled = true\noutput = \"top-bottom\"\n", settings::VERSION)).unwrap();
        app.reload_with(|| slot(settings::Store::load(path.clone())));
        let told = std::fs::read_to_string(crate::stereo::file_in(path.parent().unwrap())).unwrap();
        assert!(told.contains("Output=top-bottom"), "{told}");
    }
}
