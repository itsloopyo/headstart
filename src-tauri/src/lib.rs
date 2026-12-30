// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Headstart window. Headstart owns the tracker's UDP port so the head preview keeps
//! working once a game is enabled: every game it loads the backend into is told a port
//! of its own, and Headstart passes each tracker datagram on to all of them.

mod alert;
mod app_settings;
mod applog;
mod attach;
mod clock;
mod auto;
mod boxart;
mod content;
#[cfg(windows)]
mod elevate;
mod enable;
mod firewall;
mod games;
mod headset;
mod language;
mod launch;
mod links;
#[cfg(not(windows))]
mod linux_build;
mod offers;
mod mouse_look;
mod new_games;
#[cfg(windows)]
mod no_picture;
mod oldmods;
mod online;
mod options;
mod packages;
mod play;
mod plugin_games;
mod priority;
mod recenter;
mod relays;
mod shaping;
mod report;
mod settings;
mod share;
mod smoothing;
mod startup;
mod stereo;
mod tracker;
mod tray;
mod update;
mod vr;
mod webcam;
mod webcam_pack;
mod webcam_response;

use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use headstart_core::locale::Msg;
#[cfg(windows)]
use headstart_core::window_place;
use parking_lot::Mutex;
use tauri::Manager;
use tauri_plugin_window_state::{StateFlags, WindowExt};

use app_settings::SettingsSlot;
use games::Loaded;
use launch::Launched;
use relays::Relay;
use tracker::Tracker;

struct App {
    settings: Mutex<SettingsSlot>,
    tracker: Mutex<Tracker>,
    /// What is done to other trackers' poses as they arrive.
    shaping: Arc<shaping::Shaping>,
    /// Each enabled game, by process id.
    relays: Mutex<BTreeMap<u32, Relay>>,
    /// Headstart's own view of each player's pose (`smoothing::PlayerFilter`).
    views: Mutex<smoothing::Views>,
    /// Why the tracker smoothing could not be written into a game's file, until it can.
    smoothing_error: Mutex<Option<Msg>>,
    /// Processes Auto head tracking has acted on, with anything it has to say about one.
    auto_done: Mutex<BTreeMap<u32, Option<Msg>>>,
    /// Processes Auto head tracking found nothing to do in, and when. Looked at again later,
    /// since a game can load its engine after its window appears.
    auto_ignored: Mutex<BTreeMap<u32, Instant>>,
    /// Mouse look, in the one game it was last started in.
    mouse_look: Mutex<Option<mouse_look::Runner>>,
    /// The built-in webcam tracker's session, running or stopped with its reason.
    webcam: Mutex<Option<webcam::Running>>,
    /// The webcam's centre, kept for the next session on the same camera.
    webcam_kept: Mutex<Option<webcam::Kept>>,
    /// Auto webcam's part in the webcam.
    webcam_auto: Mutex<webcam::Auto>,
    /// The screen in a VR headset, and the headset as a tracker.
    headset: Mutex<headset::Slot>,
    /// Games Play started without their anti-cheat launcher, by process id. The child's
    /// handle is held for as long as the game runs, so its process id cannot pass to
    /// another process while Headstart still takes it for this game.
    launched: Mutex<BTreeMap<u32, Launched>>,
    /// The main window has the keyboard focus, from its Focused events. Kept here because
    /// asking the window from a thread that holds an App lock can deadlock against a command on
    /// the main thread.
    window_focused: AtomicBool,
    /// When the Tracker page last asked for the tracker port (`hold_tracker_port`).
    tracker_lease: Mutex<Option<Instant>>,
    /// Held through a whole reconcile, joins included, so one reconcile never binds a port
    /// another's old receiver still holds. The tracker lock stays free for `tracker_state`.
    reconciling: Mutex<()>,
    /// A --hidden start left the saved maximised state for the first time the window shows:
    /// maximising a hidden window shows it.
    restore_maximized: AtomicBool,
    /// Set while a text field or a key recorder in Headstart's window has focus, so a Delete
    /// typed there is not taken as the recenter key.
    typing: AtomicBool,
    /// The games Play started that it turns head tracking on in once they come up.
    plays: Mutex<play::Plays>,
    /// The player's answers to the warning about online play, by process.
    online: Mutex<online::Answers>,
    /// What Headstart's window in front of a game shows, and what waits its turn.
    alerts: Mutex<alert::Alerts>,
    /// What `game_status` keeps for each game whose backend it found loaded, by process id.
    status_tails: Mutex<BTreeMap<u32, games::StatusKept>>,
    /// The Steam app id `list_games` found for each process.
    steam_ids: games::SteamIds,
    /// The open programs `list_games` found to be no game Headstart handles.
    others: games::Others,
}

impl App {
    /// The state Headstart starts with: no game on, and its window neither shown nor focused.
    fn new(settings: SettingsSlot, tracker: Tracker) -> App {
        App {
            settings: Mutex::new(settings),
            tracker: Mutex::new(tracker),
            shaping: Arc::default(),
            relays: Mutex::new(BTreeMap::new()),
            views: Mutex::new(smoothing::Views::default()),
            smoothing_error: Mutex::new(None),
            auto_done: Mutex::new(BTreeMap::new()),
            auto_ignored: Mutex::new(BTreeMap::new()),
            mouse_look: Mutex::new(None),
            webcam: Mutex::new(None),
            webcam_kept: Mutex::new(None),
            webcam_auto: Mutex::new(webcam::Auto::default()),
            headset: Mutex::new(headset::Slot::default()),
            launched: Mutex::new(BTreeMap::new()),
            window_focused: AtomicBool::new(false),
            tracker_lease: Mutex::new(None),
            reconciling: Mutex::new(()),
            restore_maximized: AtomicBool::new(false),
            typing: AtomicBool::new(false),
            plays: Mutex::new(play::Plays::default()),
            online: Mutex::new(online::Answers::default()),
            alerts: Mutex::new(alert::Alerts::default()),
            status_tails: Mutex::new(BTreeMap::new()),
            steam_ids: Mutex::new(BTreeMap::new()),
            others: Mutex::new(BTreeMap::new()),
        }
    }

    /// Does now what dropping App would, for a process about to end without dropping it: the
    /// webcam session puts the camera's exposure and focus back, and mouse look stops. Returns
    /// which of the two was still running when it was stopped: a session that already ended
    /// stays in its slot until replaced.
    fn stop_before_exit(&self) -> StoppedForExit {
        let webcam = self.webcam.lock().as_ref().is_some_and(|w| w.running());
        webcam::end(self);
        headset::end(self);
        #[cfg(target_os = "linux")]
        share::idle::stop();
        // Taken before it is dropped: the drop joins mouse look's thread, which must not wait
        // under the mouse_look lock.
        let runner = self.mouse_look.lock().take();
        let mouse_look = runner.as_ref().is_some_and(|r| r.running());
        drop(runner);
        StoppedForExit { webcam, mouse_look }
    }
}

/// What Headstart's exit stopped.
#[derive(Debug, Clone, Copy, Default)]
struct StoppedForExit {
    webcam: bool,
    mouse_look: bool,
}

/// Whether this build of Headstart treats a pre-release game (`[game] prerelease`) as any other,
/// and lets a game no profile names be tried on the engine's defaults. A development build
/// (target\debug) does, and lists pre-release games in their own section; a release build parks
/// both: never turned on, and pre-release games never listed as supported. A development build
/// also lists each catalog package's dev build as a pre-release game beside the released one,
/// with a download and a Play of its own; a release build has no such tile, and loads a dev
/// build only for a player who turned on that package's pre-releases (`packages::follow_prereleases`).
pub const PRERELEASE_SHOWN: bool = cfg!(debug_assertions);

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let settings = app_settings::slot(settings::load());
    language::follow(&settings);
    let tracker = Tracker::new(match &settings {
        SettingsSlot::Ready(store) => store.file().tracker_port(),
        SettingsSlot::Unreadable(_) => headstart_core::opentrack::DEFAULT_PORT,
    });
    tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, args, _cwd| {
            if startup::shows_window(&args) {
                tray::show(app);
            }
        }))
        // Setup restores the window and shows it, or leaves it in the tray for --hidden.
        .plugin(
            tauri_plugin_window_state::Builder::default()
                .with_state_flags(StateFlags::all() & !StateFlags::VISIBLE)
                .skip_initial_state("main")
                .with_denylist(&[alert::LABEL])
                .build(),
        )
        .plugin(tauri_plugin_opener::init())
        .register_asynchronous_uri_scheme_protocol("boxart", |_ctx, request, responder| {
            tauri::async_runtime::spawn_blocking(move || responder.respond(boxart::serve(&request)));
        })
        .manage(App::new(settings, tracker))
        .on_window_event(|window, event| match event {
            tauri::WindowEvent::CloseRequested { api, .. } if window.label() == alert::LABEL => {
                api.prevent_close();
                alert::closed(window.app_handle());
            }
            tauri::WindowEvent::CloseRequested { api, .. } => {
                api.prevent_close();
                tray::close(window);
            }
            tauri::WindowEvent::Focused(focused) if window.label() == "main" => {
                window.app_handle().state::<App>().window_focused.store(*focused, Ordering::Relaxed);
            }
            _ => {}
        })
        .invoke_handler(tauri::generate_handler![
            games::list_games,
            enable::enable_game,
            games::game_status,
            report::report_files,
            report::shown_text,
            launch::supported_games,
            launch::installed_games,
            launch::start_game,
            launch::play_state,
            launch::play_dismiss,
            launch::play_online_warning,
            tracker::tracker_state,
            tracker::hold_tracker_port,
            app_settings::settings_state,
            app_settings::change_settings,
            app_settings::reload_settings,
            app_settings::settings_start_with_defaults,
            tracker::set_tracking,
            tracker::retry_tracker,
            recenter::set_typing,
            boxart::box_art,
            boxart::download_box_art,
            options::defaults_state,
            options::defaults_set_rows,
            options::game_options,
            options::game_set_rows,
            options::catalog_game_options,
            options::catalog_game_set_rows,
            mouse_look::mouse_look_tuning,
            mouse_look::start_mouse_look,
            mouse_look::stop_mouse_look,
            mouse_look::mouse_look_state,
            links::open_path,
            links::open_support_page,
            offers::store_offers,
            offers::open_store_offer,
            startup::start_with_windows,
            startup::set_start_with_windows,
            webcam::webcam_cameras,
            webcam::webcam_state,
            webcam::start_webcam,
            webcam::move_webcam,
            webcam::stop_webcam,
            webcam::webcam_preview,
            webcam::response_poses,
            headset::headset_state,
            webcam_response::webcam_response,
            webcam_response::edit_webcam_response,
            share::set_up_shared_camera,
            webcam::open_headcam_site,
            webcam::lan_address,
            firewall::firewall_state,
            firewall::allow_through_firewall,
            enable::allow_flatpak,
            oldmods::oldmod_uninstall,
            oldmods::oldmod_keep,
            oldmods::oldmod_check,
            oldmods::oldmod_offers,
            plugin_games::plugin_state,
            plugin_games::plugin_set_up,
            plugin_games::plugin_take_out,
            packages::package_state,
            packages::download_package,
            packages::follow_prereleases,
            packages::delete_package,
            packages::delete_packages,
            packages::packages_size,
            packages::package_settings,
            packages::package_set_settings,
            update::update_state,
            update::check_for_update,
            update::download_update,
            update::install_update,
            content::download_content,
            new_games::new_games,
            new_games::dismiss_new_games,
            alert::alert_state,
            alert::alert_answer,
            alert::alert_fit
        ])
        .setup(setup)
        .build(tauri::generate_context!())
        .expect("building HeadStart")
        .run(|app, event| {
            if let tauri::RunEvent::Exit = event {
                app.state::<App>().stop_before_exit();
                plugin_games::stop(app);
            }
        });
}

/// Startup once the window exists: an update that waits, the backends, the catalog, the tray,
/// and the window shown or left in the tray.
fn setup(app: &mut tauri::App) -> Result<(), Box<dyn std::error::Error>> {
    // First: an update that is waiting goes in before this Headstart touches a game.
    update::start(app.handle());
    app.state::<App>().settings.lock().write_stereo();
    let dir = app.path().resolve("backend", tauri::path::BaseDirectory::Resource)?;
    // The Windows headstart-cli.exe that loads a backend into a game under Wine.
    #[cfg(target_os = "linux")]
    headstart_core::inject::set_bundled_helper(app.path().resolve("wine/headstart-cli.exe", tauri::path::BaseDirectory::Resource)?);
    app.manage(Loaded(Mutex::new(content::start(app.handle(), &dir))));
    app.state::<App>().open_or_look();
    // Before anything that looks at the games: what claims a game depends on the catalog.
    packages::start(app.handle())?;
    update::watch(app.handle())?;
    content::watch(app.handle())?;
    webcam_pack::start(app.handle())?;
    tray::install(app.handle())?;
    oldmods::start(app.handle())?;
    plugin_games::start(app.handle())?;
    new_games::start(app.handle())?;
    recenter::poll_recenter_key(app.handle().clone());
    #[cfg(windows)]
    vr::watch(app.handle().clone());
    let window = app.get_webview_window("main").expect("the main window exists");
    #[cfg(windows)]
    turn_off_browser_keys(&window)?;
    // The error screen shows even for a login start: nothing runs until it is answered.
    let unread = matches!(*app.state::<App>().settings.lock(), SettingsSlot::Unreadable(_));
    if unread || startup::shows_window(&std::env::args().collect::<Vec<_>>()) {
        window.restore_state(StateFlags::all() & !StateFlags::VISIBLE)?;
        tray::show(app.handle());
    } else {
        window.restore_state(StateFlags::all() & !StateFlags::VISIBLE & !StateFlags::MAXIMIZED & !StateFlags::FULLSCREEN)?;
        app.state::<App>().restore_maximized.store(true, Ordering::Relaxed);
    }
    #[cfg(windows)]
    window_place::watch_player_moves().map_err(|e| e.to_string())?;
    start_background_threads(app.handle())?;
    Ok(())
}

#[cfg(windows)]
/// WebView2's browser keys would reload the page on Ctrl+Shift+R, the default recenter key,
/// and on F5 and Ctrl+R. Editing keys such as Ctrl+C stay.
pub(crate) fn turn_off_browser_keys(window: &tauri::WebviewWindow) -> tauri::Result<()> {
    window.with_webview(|w| {
        use webview2_com::Microsoft::Web::WebView2::Win32::ICoreWebView2Settings3;
        use windows_core::Interface;
        // SAFETY: COM calls on the webview's own thread, which with_webview runs on.
        unsafe {
            let settings = w.controller().CoreWebView2().and_then(|c| c.Settings()).expect("reading the webview's settings");
            settings
                .cast::<ICoreWebView2Settings3>()
                .and_then(|s| s.SetAreBrowserAcceleratorKeysEnabled(false))
                .expect("turning off the webview's browser keys");
        }
    })
}

/// Auto head tracking's once-a-second loop (with, on Linux, the look for a supported game running its
/// Linux build), and the watch on games Play started without their
/// anti-cheat launcher.
fn start_background_threads(app: &tauri::AppHandle) -> std::io::Result<()> {
    let handle = app.clone();
    std::thread::Builder::new().name("auto-mode".into()).spawn(move || {
        let own = std::process::id();
        #[cfg(windows)]
        let mut placer = window_place::Placer::default();
        let mut lister = attach::Lister::default();
        #[cfg(not(windows))]
        let mut linux_builds = linux_build::Watch::default();
        for tick in 0u64.. {
            std::thread::sleep(Duration::from_secs(1));
            launch::play_step(&handle, own);
            auto::step(&handle, own, tick % 3 == 0);
            webcam::auto_step(&handle);
            headset::step(&handle.state::<App>());
            #[cfg(target_os = "linux")]
            webcam::share_step(&handle);
            #[cfg(windows)]
            games::centre_windows(&handle, &mut placer);
            tray::refresh(&handle);
            if tick % 3 == 0 {
                handle.state::<App>().recheck_ports();
            }
            if tick % 2 == 0 {
                tray::refresh_attach(&handle, &mut lister);
            }
            #[cfg(not(windows))]
            if tick % 5 == 0 {
                linux_build::step(&handle, &mut linux_builds);
            }
        }
    })?;
    let watched = app.clone();
    std::thread::Builder::new().name("anticheat-watch".into()).spawn(move || loop {
        std::thread::sleep(launch::ANTICHEAT_RECHECK);
        launch::watch_launched(&watched);
    })?;
    Ok(())
}

#[cfg(test)]
mod testing {
    use std::net::UdpSocket;
    use std::sync::atomic::{AtomicU32, Ordering};

    use crate::app_settings::SettingsSlot;
    use crate::settings::{self, Edit, Setting};
    use crate::tracker::{Tracker, PLAYERS};
    use crate::App;

    /// Eight free UDP ports in a row, one per player. Outside the ports the system gives sockets
    /// bound to port 0 (from 49152 up on Windows, 32768 to 60999 on Linux), since every receiver
    /// binds one such, and below the 40000 to 49151 the game port tests take (relays.rs GAME_PORTS).
    pub fn free_ports() -> u16 {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let first = if cfg!(windows) { 30000 } else { 12000 };
        free_ports_from(first + (std::process::id() % 400) as u16 * 20, &NEXT)
    }

    /// The same from `base` on, past the blocks `next` has counted out.
    fn free_ports_from(base: u16, next: &AtomicU32) -> u16 {
        loop {
            let port = base + next.fetch_add(PLAYERS as u32, Ordering::Relaxed) as u16;
            // A port another socket holds on 127.0.0.1 alone still binds on 0.0.0.0, and that
            // socket then takes the datagrams a test sends to 127.0.0.1.
            let held: Vec<_> = (0..PLAYERS as u16)
                .map_while(|n| {
                    // Linux refuses the second bind of a port either way (relays::port_free).
                    let loopback = if cfg!(windows) { Some(UdpSocket::bind(("127.0.0.1", port + n)).ok()?) } else { None };
                    Some((loopback, UdpSocket::bind(("0.0.0.0", port + n)).ok()?))
                })
                .collect();
            if held.len() == PLAYERS {
                return port;
            }
        }
    }

    /// An App with Auto head tracking on and no game, its settings in a fresh folder.
    pub fn auto_app() -> App {
        static N: AtomicU32 = AtomicU32::new(0);
        let dir = std::env::temp_dir().join(format!("headstart-lease-{}-{}", std::process::id(), N.fetch_add(1, Ordering::Relaxed)));
        std::fs::create_dir_all(&dir).unwrap();
        let mut store = settings::Store::load(settings::path_in(&dir)).unwrap();
        store.change(&Edit::Set { setting: Setting::AutoMode(true) }).unwrap();
        let app = App::new(SettingsSlot::Ready(store), Tracker::new(free_ports()));
        app.window_focused.store(true, Ordering::Relaxed);
        app
    }

    #[test]
    fn free_ports_pass_over_a_port_held_on_loopback_alone() {
        // Ports no other test is given: this one holds those of blocks it has not been given,
        // and Linux then refuses them to the test that has.
        let base = if cfg!(windows) { 56000 } else { 21000 };
        let next = AtomicU32::new(0);
        let first = free_ports_from(base, &next);
        let step = PLAYERS as u16;
        // Windows lets 0.0.0.0 bind a port another socket holds on 127.0.0.1, and a datagram
        // sent to 127.0.0.1 then reaches that other socket.
        let held: Vec<UdpSocket> = (1..=40).filter_map(|block| UdpSocket::bind(("127.0.0.1", first + block * step + 3)).ok()).collect();
        assert!(!held.is_empty());
        let taken: Vec<u16> = held.iter().map(|s| s.local_addr().unwrap().port()).collect();
        let next = free_ports_from(base, &next);
        assert!(
            !taken.iter().any(|p| (next..next + step).contains(p)),
            "free_ports gave {next}..{}, which holds a port another socket has on 127.0.0.1",
            next + step
        );
    }
}
