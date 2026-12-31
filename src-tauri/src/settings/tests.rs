// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use super::checked::GameKey;
use super::edit::MouseLookField;
use super::view::BoxArtValues;
use super::*;
use crate::boxart::{ArtId, RawArtId};
use std::sync::atomic::{AtomicU32, Ordering};

fn temp_dir() -> PathBuf {
    static N: AtomicU32 = AtomicU32::new(0);
    let d = std::env::temp_dir().join(format!("headstart-settings-{}-{}", std::process::id(), N.fetch_add(1, Ordering::Relaxed)));
    // Windows reuses process ids, so an earlier run's folder of the same name can be there
    // with its settings still in it.
    match std::fs::remove_dir_all(&d) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => panic!("could not clear {}: {e}", d.display()),
        _ => {}
    }
    std::fs::create_dir_all(&d).unwrap();
    d
}

fn set(setting: Setting) -> Edit {
    Edit::Set { setting }
}

fn written(store: &Store) -> String {
    std::fs::read_to_string(store.path.as_path()).unwrap()
}

fn load_text(text: &str) -> Result<File, LoadError> {
    parse(text, Path::new("settings.toml"))
}

fn unreadable(e: LoadError) -> String {
    match e {
        LoadError::Unreadable { message, .. } => message,
        other => panic!("expected an unreadable file, got {other:?}"),
    }
}

const VERSION_1: &str = "version = 1\nauto_mode = false\n\n[tracker]\nport = 4300\n\n[webcam]\ntracker = \"headshot\"\ncamera = \"cam1\"\nfov_deg = 78.0\nask_camera = false\nsend_port = 5000\n\n[webcam.smoothing]\nengine = \"hold\"\namount = 0.5\nmoves = 0.4\n\n[mouse_look.\"a.exe\"]\ninvert_yaw = true\n";

#[test]
fn a_version_1_file_reads_without_its_webcam_tracker_and_is_written_at_the_current_version_at_the_next_change() {
    let dir = temp_dir();
    std::fs::write(path_in(&dir), VERSION_1).unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let same_now = load_text(&VERSION_1.replace("version = 1", &format!("version = {VERSION}")).replace("tracker = \"headshot\"\n", "")).unwrap();
    assert_eq!(File { version: VERSION, ..store.file().clone() }, same_now);
    let w = store.file().webcam();
    assert_eq!((w.camera.as_deref(), w.fov_deg, w.ask_camera, w.send_port), (Some("cam1"), 78.0, false, Some(5000)));
    assert_eq!((w.engine, w.smoothing, w.moves), (Engine::Headlock, 0.5, 0.4));
    assert_eq!(written(&store), VERSION_1, "reading leaves the file as it was");
    store.change(&set(Setting::AutoMode(false))).unwrap();
    let text = written(&store);
    assert!(text.starts_with(&format!("{HEADER}version = 26\n")), "{text}");
    assert!(!text.contains("tracker ="), "{text}");
    assert_eq!(Store::load(path_in(&dir)).unwrap().file(), &same_now);
}

#[test]
fn a_version_1_file_that_chose_mediapipe_reads_with_its_other_webcam_values() {
    for (name, engine) in [("steady", Engine::Steady), ("hold", Engine::Headlock), ("headlock", Engine::Headlock), ("accela", Engine::Accela), ("one_euro", Engine::OneEuro), ("off", Engine::Off)] {
        let text = format!("version = 1\n\n[webcam]\ntracker = \"mediapipe\"\nfov_deg = 78.0\n\n[webcam.smoothing]\nengine = \"{name}\"\namount = 0.6\n");
        let w = load_text(&text).unwrap().webcam();
        assert_eq!((w.fov_deg, w.engine, w.smoothing), (78.0, engine, 0.6), "{name}");
    }
    for text in ["version = 1\nwebcam = { tracker = \"mediapipe\", fov_deg = 78.0 }\n", "version = 1\nwebcam.tracker = \"headshot\"\nwebcam.fov_deg = 78.0\n"] {
        assert_eq!(load_text(text).unwrap().webcam().fov_deg, 78.0, "{text}");
    }
    let dir = temp_dir();
    std::fs::write(path_in(&dir), "version = 1\n\n[webcam]\ntracker = \"mediapipe\"\n").unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert_eq!(store.file().webcam(), File::default().webcam());
    store.change(&set(Setting::AutoMode(true))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\nauto_mode = true\n"));
}

#[test]
fn a_version_1_file_is_still_checked_key_by_key() {
    let m = unreadable(load_text("version = 1\n\n[webcam]\ntracker = \"opentrack\"\n").unwrap_err());
    assert!(m.contains("[webcam] tracker is \"opentrack\""), "{m}");
    let m = unreadable(load_text("version = 1\n\n[webcam]\ntracker = \"headshot\"\nfov = 78.0\n").unwrap_err());
    assert!(m.contains("fov"), "{m}");
    let m = unreadable(load_text("version = 1\n\n[webcam]\ntracker = \"headshot\"\nfov_deg = 140.0\n").unwrap_err());
    assert!(m.contains("fov_deg is 140"), "{m}");
    let m = unreadable(load_text("version = 1\n\n[webcam]\nfov = 78.0\n").unwrap_err());
    assert!(m.contains("line 4") && m.contains("fov"), "{m}");
}

#[test]
fn a_version_2_file_has_no_webcam_tracker_key() {
    let m = unreadable(load_text("version = 2\n\n[webcam]\ntracker = \"headshot\"\n").unwrap_err());
    assert!(m.contains("line 4") && m.contains("unknown field `tracker`"), "{m}");
}

#[test]
fn a_version_below_1_is_refused() {
    let m = unreadable(load_text("version = 0\n").unwrap_err());
    assert_eq!(m, format!("its version is 0; this HeadStart reads versions 1 to {VERSION}"));
}

#[test]
fn a_version_2_file_reads_as_it_stands_and_is_written_at_the_current_version_at_the_next_change() {
    let dir = temp_dir();
    std::fs::write(path_in(&dir), "version = 2\nauto_mode = false\n\n[webcam]\nfov_deg = 78.0\n").unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert_eq!((store.file().auto_mode, store.file().webcam().fov_deg), (Some(false), 78.0));
    store.change(&set(Setting::OneGameList(true))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\nauto_mode = false\none_game_list = true\n\n[webcam]\nfov_deg = 78.0\n"));
}

#[test]
fn the_games_page_is_grouped_until_put_in_one_list_and_grouped_again_once_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.view().one_game_list);
    store.change(&set(Setting::WebcamFov(78.0))).unwrap();
    let on: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"one_game_list","value":true}}"#).unwrap();
    store.change(&on).unwrap();
    assert!(store.view().one_game_list);
    assert_eq!(written(&store), format!("{HEADER}version = 26\none_game_list = true\n\n[webcam]\nfov_deg = 78.0\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"one_game_list"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(!store.view().one_game_list);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nfov_deg = 78.0\n"));
}

#[test]
fn the_webcam_question_is_asked_until_turned_off_and_asked_again_once_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().webcam.ask_camera);
    assert!(!store.view().webcam.set.ask_camera);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"webcam_ask_camera","value":false}}"#).unwrap();
    store.change(&off).unwrap();
    assert!(!store.view().webcam.ask_camera);
    assert!(store.view().webcam.set.ask_camera);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nask_camera = false\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_ask_camera"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(store.view().webcam.ask_camera);
    assert_eq!(store.file().webcam, None);
}

#[test]
fn the_webcam_starts_by_itself_until_that_is_turned_off_and_again_once_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().webcam.auto_start);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"webcam_auto_start","value":false}}"#).unwrap();
    store.change(&off).unwrap();
    assert!(!store.view().webcam.auto_start);
    assert!(!store.file().webcam_auto_on());
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nauto_start = false\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_auto_start"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(store.view().webcam.auto_start);
    assert!(store.file().webcam_auto_on());
    assert_eq!(store.file().webcam, None);
    assert!(!store.file().auto_on() && store.file().webcam_auto_on(), "with Auto head tracking off the webcam still starts for a game turned on by hand");
    store.change(&set(Setting::AutoMode(true))).unwrap();
    store.change(&off).unwrap();
    assert!(store.file().auto_on() && !store.file().webcam_auto_on(), "Auto head tracking still turns games on");
}

#[test]
fn closing_the_window_keeps_headstart_in_the_tray_until_that_is_turned_off_and_again_once_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().close_to_tray);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"close_to_tray","value":false}}"#).unwrap();
    store.change(&off).unwrap();
    assert!(!store.view().close_to_tray);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nclose_to_tray = false\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"close_to_tray"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(store.view().close_to_tray);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
}

#[test]
fn headstart_has_not_said_it_is_in_the_tray_until_it_records_that_it_has() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.file().told_about_tray());
    store.change(&set(Setting::ToldAboutTray(true))).unwrap();
    assert!(store.file().told_about_tray());
    assert_eq!(written(&store), format!("{HEADER}version = 26\ntold_about_tray = true\n"));
    assert!(Store::load(store.path.clone()).unwrap().file().told_about_tray());
}

#[test]
fn being_told_about_the_minimized_window_is_kept_apart_from_the_tray() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::ToldAboutTray(true))).unwrap();
    assert!(!store.file().told_about_minimize());
    store.change(&set(Setting::ToldAboutMinimize(true))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\ntold_about_tray = true\ntold_about_minimize = true\n"));
    assert!(Store::load(store.path.clone()).unwrap().file().told_about_minimize());
    assert!(!load_text("version = 12\ntold_about_tray = true\n").unwrap().told_about_minimize());
}

#[test]
fn a_version_4_file_reads_as_it_stands_with_the_close_button_keeping_headstart_in_the_tray() {
    let file = load_text("version = 4\n\n[webcam]\nauto_start = false\n").unwrap();
    assert!(file.close_to_tray() && !file.told_about_tray());
}

#[test]
fn the_webcam_levels_by_the_camera_tilt_until_that_is_turned_off_and_again_once_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().webcam.camera_tilt);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"webcam_camera_tilt","value":false}}"#).unwrap();
    assert!(off.touches_webcam_tuning(), "a running session takes it at once");
    store.change(&off).unwrap();
    assert!(!store.view().webcam.camera_tilt);
    assert_eq!(written(&store), format!("{HEADER}version = 26

[webcam]
camera_tilt = false
"));
    assert!(!Store::load(store.path.clone()).unwrap().view().webcam.camera_tilt);
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_camera_tilt"}}"#).unwrap();
    assert!(reset.touches_webcam_tuning());
    store.change(&reset).unwrap();
    assert!(store.view().webcam.camera_tilt);
    assert_eq!(store.file().webcam, None);
}

#[test]
fn the_webcam_is_shared_only_once_that_is_turned_on() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.view().webcam.share);
    assert!(!load_text("version = 15\n\n[webcam]\nauto_start = false\n").unwrap().webcam().share);
    let on: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"webcam_share","value":true}}"#).unwrap();
    assert!(on.touches_webcam_tuning(), "a running session takes it at once");
    store.change(&on).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nshare = true\n"));
    assert!(Store::load(store.path.clone()).unwrap().view().webcam.share);
    let off: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_share"}}"#).unwrap();
    assert!(off.touches_webcam_tuning());
    store.change(&off).unwrap();
    assert!(!store.view().webcam.share);
    assert_eq!(store.file().webcam, None);
}

#[test]
fn a_version_8_file_reads_as_it_stands_with_the_webcam_levelling_by_the_camera_tilt() {
    assert!(load_text("version = 8

[webcam]
auto_start = false
").unwrap().webcam().camera_tilt);
}

#[test]
fn a_version_3_file_reads_as_it_stands_with_the_webcam_starting_by_itself() {
    assert!(load_text("version = 3\none_game_list = true\n").unwrap().webcam().auto_start);
    assert!(!load_text("version = 4\n\n[webcam]\nauto_start = false\n").unwrap().webcam().auto_start);
}

#[test]
fn a_listed_camera_gets_its_own_field_of_view_until_the_player_sets_one() {
    let lifecam = r"\\?\usb#vid_045e&pid_0772&mi_00#b&35047469&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\global";
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert_eq!((store.view().webcam.fov_deg, store.view().webcam.fov_listed), (DEFAULT_FOV_DEG, None));
    store.change(&set(Setting::WebcamCamera(lifecam.into()))).unwrap();
    let w = store.view().webcam;
    assert_eq!((w.fov_deg, w.fov_listed.map(|l| l.product), w.set.fov_deg), (75.0, Some("Microsoft LifeCam Studio"), false));
    store.change(&set(Setting::WebcamFov(60.0))).unwrap();
    assert_eq!((store.view().webcam.fov_deg, store.view().webcam.set.fov_deg), (60.0, true));
    store.change(&Edit::Reset { key: Key::WebcamFov }).unwrap();
    assert_eq!(store.view().webcam.fov_deg, 75.0);
    store.change(&set(Setting::WebcamCamera("cam1".into()))).unwrap();
    assert_eq!(store.view().webcam.fov_deg, DEFAULT_FOV_DEG);
    // Auto webcam may run a camera that is not the chosen one.
    assert_eq!(store.file().webcam_on(Some(lifecam)).fov_deg, 75.0);
    store.change(&set(Setting::WebcamFov(60.0))).unwrap();
    assert_eq!(store.file().webcam_on(Some(lifecam)).fov_deg, 60.0);
}

#[test]
fn resetting_the_webcam_question_keeps_the_chosen_camera() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::WebcamCamera("cam1".into()))).unwrap();
    store.change(&set(Setting::WebcamAskCamera(false))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\ncamera = \"cam1\"\nask_camera = false\n"));
    store.change(&Edit::Reset { key: Key::WebcamAskCamera }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\ncamera = \"cam1\"\n"));
    assert!(store.view().webcam.ask_camera);
}

#[test]
fn no_file_reads_as_every_default_and_writes_nothing() {
    let dir = temp_dir();
    let store = Store::load(path_in(&dir)).unwrap();
    assert_eq!(store.file().tracker_port(), DEFAULT_PORT);
    assert_eq!(store.file().auto_mode, None);
    assert_eq!(store.file().webcam().fov_deg, DEFAULT_FOV_DEG);
    assert_eq!(store.file().mouse_look("game.exe").tuning, Tuning::default());
    assert!(!path_in(&dir).exists());
}

#[test]
fn one_change_writes_the_version_and_that_key_only() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::WebcamFov(78.0))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nfov_deg = 78.0\n"));
}

#[test]
fn a_change_that_leaves_the_file_s_text_as_it_is_writes_nothing() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    store.change(&set(Setting::WebcamFov(78.0))).unwrap();
    // A folder where the temporary file goes makes every write fail.
    std::fs::create_dir(path_in(&dir).with_extension("toml.tmp")).unwrap();
    store.change(&set(Setting::WebcamFov(78.0))).unwrap();
    assert!(matches!(store.change(&set(Setting::WebcamFov(80.0))), Err(ChangeError::Failed { .. })));
    assert_eq!(store.file().webcam().fov_deg, 78.0);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nfov_deg = 78.0\n"));
}

#[test]
fn a_kept_old_mod_is_listed_once_in_order_and_reset_offers_it_again() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::KeepOldMod("unreal/The Ascent".into()))).unwrap();
    store.change(&set(Setting::KeepOldMod("rage/Red Dead Redemption 2".into()))).unwrap();
    store.change(&set(Setting::KeepOldMod("unreal/The Ascent".into()))).unwrap();
    assert_eq!(
        written(&store),
        format!("{HEADER}version = 26\n\n[old_mods]\nkeep = [\"rage/Red Dead Redemption 2\", \"unreal/The Ascent\"]\n")
    );
    assert!(store.file().keeps_old_mod("unreal/The Ascent"));
    assert!(!store.file().keeps_old_mod("unreal/Thief"));
    store.change(&Edit::Reset { key: Key::KeepOldMod { game: "unreal/The Ascent".into() } }).unwrap();
    store.change(&Edit::Reset { key: Key::KeepOldMod { game: "rage/Red Dead Redemption 2".into() } }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
}

#[test]
fn a_quiet_game_is_kept_once_until_reset_and_a_version_11_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.file().quiet_game("lithtech/F.E.A.R."));
    let fear: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"quiet_game","value":"lithtech/F.E.A.R."}}"#).unwrap();
    store.change(&fear).unwrap();
    store.change(&fear).unwrap();
    assert!(store.file().quiet_game("lithtech/F.E.A.R."));
    assert!(!store.file().quiet_game("unreal/Thief"));
    assert_eq!(store.view().quiet_games, ["lithtech/F.E.A.R."]);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nquiet_games = [\"lithtech/F.E.A.R.\"]\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"quiet_game","game":"lithtech/F.E.A.R."}}"#).unwrap();
    store.change(&reset).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(store.change(&set(Setting::QuietGame("F.E.A.R.".into()))).is_err(), "a game key names its backend");
    let older = load_text("version = 11\nnewest_first = true\n").unwrap();
    assert!(older.quiet_games.is_none() && older.newest_first == Some(true));
}

#[test]
fn a_favourite_game_is_listed_once_in_order_and_a_version_7_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().favourite_games.is_empty());
    let thief: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"favourite_game","value":"unreal/Thief"}}"#).unwrap();
    store.change(&thief).unwrap();
    store.change(&set(Setting::FavouriteGame("rage/Red Dead Redemption 2".into()))).unwrap();
    store.change(&thief).unwrap();
    assert_eq!(store.view().favourite_games, ["rage/Red Dead Redemption 2", "unreal/Thief"]);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nfavourite_games = [\"rage/Red Dead Redemption 2\", \"unreal/Thief\"]\n"));
    let not_one: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"favourite_game","game":"unreal/ABZU"}}"#).unwrap();
    store.change(&not_one).unwrap();
    assert_eq!(store.view().favourite_games.len(), 2);
    let no_thief: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"favourite_game","game":"unreal/Thief"}}"#).unwrap();
    store.change(&no_thief).unwrap();
    assert_eq!(store.view().favourite_games, ["rage/Red Dead Redemption 2"]);
    store.change(&Edit::Reset { key: Key::FavouriteGame { game: "rage/Red Dead Redemption 2".into() } }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));

    assert!(store.change(&set(Setting::FavouriteGame("Thief".into()))).is_err());
    assert!(store.change(&Edit::Reset { key: Key::FavouriteGame { game: "Thief".into() } }).is_err());
    let older = load_text("version = 7\nnewest_first = true\n").unwrap();
    assert!(older.favourite_games.is_none() && older.newest_first == Some(true));
    let by_hand = load_text("version = 8\nfavourite_games = [\"unreal/Thief\", \"rage/Red Dead Redemption 2\"]\n[webcam]\nfov_deg = 78.0").unwrap();
    let games: Vec<&str> = by_hand.favourite_games.as_ref().unwrap().get().iter().map(GameKey::get).collect();
    assert_eq!(games, ["rage/Red Dead Redemption 2", "unreal/Thief"]);
    let twice = load_text("version = 8\nfavourite_games = [\"unreal/Thief\", \"unreal/Thief\"]");
    assert!(matches!(twice, Err(LoadError::Unreadable { message, .. }) if message.contains("favourite_games = [") && message.contains("the list holds \"unreal/Thief\" twice")));
}

#[test]
fn a_game_key_must_name_a_backend_and_a_game() {
    let mut f = File { version: VERSION, ..File::default() };
    for bad in ["", "unreal", "/Thief", "unreal/ ", "unreal/Thief\n", " unreal/Thief", "unreal /Thief", "unreal/Thief "] {
        assert!(f.apply(&Edit::Set { setting: Setting::KeepOldMod(bad.into()) }).is_err(), "{bad:?}");
    }
    assert!(load_text("version = 2\n[old_mods]\nkeep = [\"Thief\"]").is_err());
    assert!(load_text("version = 2\n[old_mods]\nkeep = [\"unreal/Thief\"]").unwrap().keeps_old_mod("unreal/Thief"));
}

#[test]
fn a_hand_written_keep_list_reads_sorted_and_refuses_a_key_twice() {
    let f = load_text("version = 2\n[old_mods]\nkeep = [\"unreal/Thief\", \"rage/Red Dead Redemption 2\"]").unwrap();
    let keep: Vec<&str> = f.old_mods.as_ref().unwrap().keep.get().iter().map(GameKey::get).collect();
    assert_eq!(keep, ["rage/Red Dead Redemption 2", "unreal/Thief"]);
    let twice = load_text("version = 2\n[old_mods]\nkeep = [\"unreal/Thief\", \"unreal/Thief\"]");
    assert!(matches!(twice, Err(LoadError::Unreadable { message, .. }) if message.contains("keep = [") && message.contains("the list holds \"unreal/Thief\" twice")));
    assert!(load_text("version = 2\n[old_mods]").is_err(), "a table without keep is not a file HeadStart writes");
    assert!(load_text("version = 2\n[old_mods]\nkeep = []").unwrap().old_mods.unwrap().keep.get().is_empty());
}

#[test]
fn box_art_offers_add_up_in_order_and_don_t_ask_again_resets_to_asking() {
    let dir = std::env::temp_dir().join(format!("headstart-boxart-settings-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert_eq!(store.view().box_art, BoxArtValues { ask: true, ask_set: false, offered: vec![] });
    let offered: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"box_art_offered","value":[2677660,1569580]}}"#).unwrap();
    store.change(&offered).unwrap();
    store.change(&set(Setting::BoxArtOffered(vec![RawArtId::Number(3293010), RawArtId::Number(1569580)]))).unwrap();
    let ask: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"box_art_ask","value":false}}"#).unwrap();
    store.change(&ask).unwrap();
    let minecraft: Edit =
        serde_json::from_str(r#"{"kind":"set","setting":{"key":"box_art_offered","value":["Microsoft.MinecraftUWP",2677660]}}"#).unwrap();
    store.change(&minecraft).unwrap();
    assert_eq!(
        store.view().box_art,
        BoxArtValues {
            ask: false,
            ask_set: true,
            offered: vec![
                ArtId::Steam(1569580),
                ArtId::Steam(2677660),
                ArtId::Steam(3293010),
                ArtId::Microsoft("Microsoft.MinecraftUWP".into())
            ]
        }
    );
    assert_eq!(
        written(&store),
        format!("{HEADER}version = 26\n\n[box_art]\nask = false\noffered = [1569580, 2677660, 3293010, \"Microsoft.MinecraftUWP\"]\n")
    );
    assert_eq!(Store::load(path_in(&dir)).unwrap().view().box_art.offered.len(), 4);
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"box_art_ask"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(store.view().box_art.ask);
    assert!(!store.view().box_art.ask_set);
    let forget: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"box_art_offered"}}"#).unwrap();
    store.change(&forget).unwrap();
    assert_eq!(store.file().box_art, None);
    for bad in [RawArtId::Number(0), RawArtId::Number(-1), RawArtId::Number(i64::from(u32::MAX) + 1), RawArtId::Text("A_B".into())] {
        assert!(store.change(&set(Setting::BoxArtOffered(vec![bad.clone()]))).is_err(), "{bad:?}");
    }
    std::fs::remove_dir_all(&dir).unwrap();
    assert!(load_text("version = 2\n[box_art]\noffered = [620, 620]").unwrap_err().to_string().contains("offered holds Steam app 620 twice"));
    assert!(load_text("version = 2\n[box_art]\noffered = [620, \"x y\"]").unwrap_err().to_string().contains("not a Microsoft Store package name"));
}

#[test]
fn keep_old_mod_edits_read_from_the_page_json_and_show_in_the_view() {
    let set: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"keep_old_mod","value":"unreal/Thief"}}"#).unwrap();
    assert_eq!(set, Edit::Set { setting: Setting::KeepOldMod("unreal/Thief".into()) });
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"keep_old_mod","game":"unreal/Thief"}}"#).unwrap();
    assert_eq!(reset, Edit::Reset { key: Key::KeepOldMod { game: "unreal/Thief".into() } });
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set).unwrap();
    assert_eq!(store.view().kept_old_mods, ["unreal/Thief"]);
    store.change(&reset).unwrap();
    assert!(store.view().kept_old_mods.is_empty());
    let typo: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"keep_old_mod","game":"unreal/Thief "}}"#).unwrap();
    assert!(matches!(store.change(&typo), Err(ChangeError::Refused { message }) if message.contains("no spaces around either part")));
}

#[test]
fn reset_removes_the_key_and_an_emptied_table() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::AutoMode(true))).unwrap();
    store.change(&set(Setting::TrackerPort(5555))).unwrap();
    store.change(&set(Setting::WebcamSmoothingAmount(0.5))).unwrap();
    store.change(&Edit::Reset { key: Key::TrackerPort }).unwrap();
    store.change(&Edit::Reset { key: Key::WebcamSmoothingAmount }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\nauto_mode = true\n"));
    assert_eq!(store.file().tracker_port(), DEFAULT_PORT);
}

#[test]
fn the_recenter_key_is_delete_or_ctrl_shift_r_until_set_and_reads_by_name_only() {
    assert_eq!(load_text("version = 2").unwrap().recenter_key(), "Delete, Ctrl+Shift+R");
    assert_eq!(load_text("version = 2\nrecenter_key = \"home, ctrl+shift+r\"").unwrap().recenter_key(), "Home, Ctrl+Shift+R");
    assert_eq!(load_text("version = 2\nrecenter_key = \"\"").unwrap().recenter_key(), "", "empty is no key");
    assert!(load_text("version = 2\nrecenter_key = \"0x24\"").is_err());
    let mut f = File { version: VERSION, ..File::default() };
    f.apply(&Edit::Set { setting: Setting::RecenterKey("F9".into()) }).unwrap();
    assert_eq!(f.recenter_key(), "F9");
    assert!(f.apply(&Edit::Set { setting: Setting::RecenterKey("Ctrl+".into()) }).is_err());
    f.apply(&Edit::Reset { key: Key::RecenterKey }).unwrap();
    assert_eq!((f.recenter_key(), f.recenter_key.is_none()), ("Delete, Ctrl+Shift+R", true));
}

#[test]
fn newest_first_is_off_until_turned_on_and_a_version_6_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.view().newest_first);
    let on: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"newest_first","value":true}}"#).unwrap();
    store.change(&on).unwrap();
    assert!(store.view().newest_first);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nnewest_first = true\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"newest_first"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(!store.view().newest_first);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    let older = load_text("version = 6\nupdate_automatically = false\n").unwrap();
    assert!(older.newest_first.is_none() && !older.update_automatically());
}

#[test]
fn updating_automatically_is_on_until_turned_off_and_a_version_5_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().update_automatically);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"update_automatically","value":false}}"#).unwrap();
    store.change(&off).unwrap();
    assert!(!store.view().update_automatically);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nupdate_automatically = false\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"update_automatically"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert!(store.view().update_automatically);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    let older = load_text("version = 5\nclose_to_tray = false\n").unwrap();
    assert!(older.update_automatically() && !older.close_to_tray());
}

#[test]
fn the_response_leaves_other_trackers_alone_until_asked_and_a_version_18_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.view().tracker_response);
    let on: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"tracker_response","value":true}}"#).unwrap();
    assert!(on.touches_webcam_tuning(), "the tracker port takes it as it changes");
    store.change(&on).unwrap();
    assert!(store.view().tracker_response);
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[tracker]\nresponse = true\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"tracker_response"}}"#).unwrap();
    assert!(reset.touches_webcam_tuning());
    store.change(&reset).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(!load_text("version = 18\n\n[tracker]\nport = 4300\n").unwrap().tracker_response());
}

#[test]
fn the_firewall_warning_is_on_until_turned_off_and_a_version_16_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(store.view().firewall_warning);
    let off: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"firewall_warning","value":false}}"#).unwrap();
    store.change(&off).unwrap();
    assert!(!store.view().firewall_warning);
    assert_eq!(written(&store), format!("{HEADER}version = 26\nfirewall_warning = false\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"firewall_warning"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(load_text("version = 16\ntest_updates = true\n").unwrap().firewall_warning());
}

#[test]
fn testing_updates_is_off_until_turned_on_and_a_version_14_file_reads_as_it_stands() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.view().test_updates);
    let on: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"test_updates","value":true}}"#).unwrap();
    store.change(&on).unwrap();
    assert!(store.view().test_updates);
    assert_eq!(written(&store), format!("{HEADER}version = 26\ntest_updates = true\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"test_updates"}}"#).unwrap();
    store.change(&reset).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(!load_text("version = 14\nupdate_automatically = false\n").unwrap().test_updates());
}

#[test]
fn auto_mode_reads_as_on_or_off_and_is_off_until_turned_on() {
    assert_eq!(load_text("version = 2\nauto_mode = true").unwrap().auto_mode, Some(true));
    assert_eq!(load_text("version = 2\nauto_mode = false").unwrap().auto_mode, Some(false));
    assert_eq!(load_text("version = 2").unwrap().auto_mode, None);
    assert!(load_text("version = 2\nauto_mode = true").unwrap().auto_on());
    assert!(!load_text("version = 2").unwrap().auto_on());
    assert!(!load_text("version = 2\nauto_mode = false").unwrap().auto_on());
}

#[test]
fn an_unknown_key_is_named_with_its_line() {
    let m = unreadable(load_text("version = 2\n\n[tracker]\nprot = 4242\n").unwrap_err());
    assert!(m.contains("line 4"), "{m}");
    assert!(m.contains("prot"), "{m}");
}

#[test]
fn a_missing_version_names_the_file() {
    let e = load_text("auto_mode = true\n").unwrap_err();
    assert_eq!(e.to_string(), "HeadStart could not read settings.toml: it has no version line, so HeadStart cannot tell which HeadStart wrote it");
}

#[test]
fn a_newer_file_says_so_even_with_keys_this_headstart_does_not_know() {
    let e = load_text(&format!("version = {}\nsomething_new = 3\n[brand_new]\nx = 1\n", VERSION + 1)).unwrap_err();
    assert_eq!(e, LoadError::Newer { path: "settings.toml".into(), version: VERSION + 1 });
}

#[test]
fn values_out_of_range_fail_with_their_line() {
    for (text, line, what) in [
        ("version = 2\n[tracker]\nport = 65529\n", "line 3", "tracker port is 65529"),
        ("version = 2\n[tracker]\nport = 0\n", "line 3", "tracker port is 0"),
        ("version = 2\n[webcam]\nfov_deg = 140.0\n", "line 3", "fov_deg is 140"),
        ("version = 2\n[webcam.smoothing]\namount = 1.5\n", "line 3", "amount is 1.5"),
        ("version = 2\n[webcam.smoothing]\nengine = \"fast\"\n", "line 3", "unknown variant `fast`"),
        ("version = 2\n[mouse_look.\"a.exe\"]\ncounts_per_degree = inf\n", "line 3", "counts_per_degree is inf"),
        ("version = 2\n[mouse_look.\"a.exe\"]\ncounts_per_degree = 0.0\n", "line 3", "counts_per_degree is 0"),
    ] {
        let m = unreadable(load_text(text).unwrap_err());
        assert!(m.contains(line) && m.contains(what), "{text}: {m}");
    }
}

#[test]
fn a_change_out_of_range_is_refused_and_nothing_is_written() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    let e = store.change(&set(Setting::TrackerPort(70000))).unwrap_err();
    assert!(matches!(e, ChangeError::Refused { .. }), "{e:?}");
    assert!(!store.path.as_path().exists());
}

#[test]
fn two_changes_made_at_once_both_land() {
    let store = std::sync::Arc::new(parking_lot::Mutex::new(Store::load(path_in(&temp_dir())).unwrap()));
    let a = {
        let s = store.clone();
        std::thread::spawn(move || s.lock().change(&set(Setting::TrackerPort(5000))).unwrap())
    };
    let b = {
        let s = store.clone();
        std::thread::spawn(move || s.lock().change(&set(Setting::WebcamFov(90.0))).unwrap())
    };
    a.join().unwrap();
    b.join().unwrap();
    let s = store.lock();
    let back = Store::load(s.path.as_path().to_path_buf()).unwrap();
    assert_eq!(back.file().tracker_port(), 5000);
    assert_eq!(back.file().webcam().fov_deg, 90.0);
}

#[test]
fn a_failed_write_leaves_memory_and_the_file_as_they_were() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    store.change(&set(Setting::AutoMode(false))).unwrap();
    let before = written(&store);
    std::fs::create_dir(dir.join("settings.toml.tmp")).unwrap();
    let e = store.change(&set(Setting::TrackerPort(6000))).unwrap_err();
    assert!(matches!(e, ChangeError::Failed { .. }), "{e:?}");
    assert_eq!(store.file().tracker_port(), DEFAULT_PORT);
    assert_eq!(written(&store), before);
}

#[test]
fn a_change_after_a_hand_edit_is_refused_and_leaves_the_edit() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::AutoMode(true))).unwrap();
    let edited = format!("{HEADER}version = 4\nauto_mode = false\n");
    std::fs::write(store.path.as_path(), &edited).unwrap();
    let e = store.change(&set(Setting::TrackerPort(6000))).unwrap_err();
    assert!(matches!(e, ChangeError::Changed { .. }), "{e:?}");
    assert_eq!(written(&store), edited);
    assert_eq!(store.file().auto_mode, Some(true));
}

#[test]
fn a_written_file_reads_back_the_same() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    for edit in [
        set(Setting::AutoMode(true)),
        set(Setting::TrackerPort(4300)),
        set(Setting::WebcamCamera(r"\\?\usb#vid_046d&pid_085e#cam".into())),
        set(Setting::WebcamFov(78.0)),
        set(Setting::WebcamSmoothingEngine(Engine::OneEuro)),
        set(Setting::WebcamSmoothingAmount(0.6)),
        set(Setting::MouseLook { exe: "eldenring.exe".into(), field: MouseLookField::CountsPerDegree(12.5) }),
        set(Setting::MouseLook { exe: "eldenring.exe".into(), field: MouseLookField::InvertPitch(true) }),
    ] {
        store.change(&edit).unwrap();
    }
    let back = Store::load(store.path.as_path().to_path_buf()).unwrap();
    assert_eq!(back.file(), store.file());
    assert!(written(&store).contains("[mouse_look.\"eldenring.exe\"]"));
}

#[test]
fn an_unreadable_file_moves_aside_but_a_newer_one_does_not() {
    let dir = temp_dir();
    let path = path_in(&dir);
    std::fs::write(&path, "version = 2\nbroken = \n").unwrap();
    let problem = Store::load(path.clone()).unwrap_err();
    let aside = move_aside(&problem, "20261105-061500").unwrap();
    assert_eq!(aside, dir.join("settings.toml.unreadable-20261105-061500"));
    assert!(!path.exists());
    let newer = LoadError::Newer { path: path.display().to_string(), version: VERSION + 1 };
    assert!(move_aside(&newer, "x").is_err());
}

const OWNER_JSON: &str = r#"{
  "tracker_port": 4242,
  "auto": false,
  "mouse_look": {},
  "webcam": {
    "camera": "\\\\?\\usb#vid_045e&pid_0772#global",
    "fov_deg": 57.0,
    "smoothing": 1.0,
    "engine": "one_euro"
  }
}"#;

#[test]
fn an_earlier_settings_json_carries_over_its_choices_once_and_stays() {
    let dir = temp_dir();
    let legacy = dir.join("settings.json");
    std::fs::write(&legacy, OWNER_JSON).unwrap();
    let store = Store::load_carrying(path_in(&dir), &legacy).unwrap();
    let w = store.file().webcam();
    assert_eq!(w.camera.as_deref(), Some(r"\\?\usb#vid_045e&pid_0772#global"));
    assert_eq!((w.fov_deg, w.smoothing, w.engine), (57.0, 1.0, Engine::OneEuro));
    assert_eq!(store.file().auto_mode, None);
    assert!(store.file().tracker.is_none());
    assert_eq!(std::fs::read_to_string(&legacy).unwrap(), OWNER_JSON);
    let text = written(&store);
    assert!(!text.contains("port") && !text.contains("auto_mode") && !text.contains("mouse_look"), "{text}");
    // (The field of view that file had by default was never a choice.)
    std::fs::write(&legacy, OWNER_JSON.replace("57.0", "56.0")).unwrap();
    assert!(!Store::load_carrying(path_in(&temp_dir()), &legacy).unwrap().view().webcam.set.fov_deg);
    std::fs::write(&legacy, r#"{"tracker_port": 5000}"#).unwrap();
    let again = Store::load_carrying(path_in(&dir), &legacy).unwrap();
    assert_eq!(again.file().tracker_port(), DEFAULT_PORT);
}

#[test]
fn an_earlier_settings_json_carries_only_what_differs_from_its_defaults() {
    let dir = temp_dir();
    let legacy = dir.join("settings.json");
    let json = r#"{"tracker_port": 5000, "auto": true, "mouse_look": {"a.exe": {"counts_per_degree": 40.0, "invert_yaw": true, "invert_pitch": false, "pause_on_cursor": true}, "b.exe": {"counts_per_degree": 40.0}}, "webcam": {"camera": null, "fov_deg": 56.0, "smoothing": 0.75, "engine": "accela"}}"#;
    std::fs::write(&legacy, json).unwrap();
    let store = Store::load_carrying(path_in(&dir), &legacy).unwrap();
    assert_eq!(
        written(&store),
        format!("{HEADER}version = 26\n\n[tracker]\nport = 5000\n\n[mouse_look.\"a.exe\"]\ninvert_yaw = true\n")
    );
}

#[test]
fn move_smoothing_is_at_its_default_until_set_and_a_reset_takes_it_back() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert_eq!((store.file().webcam().moves, store.file().webcam().set.moves), (WEBCAM_SMOOTHING.moves, false));
    store.change(&set(Setting::WebcamSmoothingMoves(0.5))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26

[webcam.smoothing]
moves = 0.5
"));
    assert_eq!(Store::load(path_in(&dir)).unwrap().file().webcam().moves, 0.5);
    store.change(&Edit::Reset { key: Key::WebcamSmoothingMoves }).unwrap();
    assert_eq!(store.file().webcam().moves, WEBCAM_SMOOTHING.moves);
    assert!(store.change(&set(Setting::WebcamSmoothingMoves(1.5))).is_err(), "a move smoothing past 100% is refused");
}

#[test]
fn the_move_filter_and_its_amount_are_at_their_defaults_until_set_and_a_reset_takes_them_back() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let w = store.file().webcam();
    assert_eq!((w.move_filter, w.move_amount), (MoveFilter::webcam_default(), WEBCAM_SMOOTHING.after_headlock));
    assert_eq!((w.set.move_filter, w.set.move_amount), (false, false));
    let picked: Edit = serde_json::from_str(r#"{"kind": "set", "setting": {"key": "webcam_smoothing_move_filter", "value": "accela"}}"#).unwrap();
    assert!(picked.touches_webcam_tuning());
    store.change(&picked).unwrap();
    store.change(&set(Setting::WebcamSmoothingMoveAmount(0.6))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam.smoothing]\nmove_filter = \"accela\"\nmove_amount = 0.6\n"));
    let w = Store::load(path_in(&dir)).unwrap().file().webcam();
    assert_eq!((w.move_filter, w.move_amount, w.set.move_filter, w.set.move_amount), (MoveFilter::Accela, 0.6, true, true));
    assert!(store.change(&set(Setting::WebcamSmoothingMoveAmount(1.5))).is_err());
    store.change(&Edit::Reset { key: Key::WebcamSmoothingMoveFilter }).unwrap();
    assert_eq!(store.file().webcam().move_filter, MoveFilter::webcam_default());
    store.change(&Edit::Reset { key: Key::WebcamSmoothingMoveAmount }).unwrap();
    assert_eq!(store.file().webcam, None, "a table left with nothing set is dropped");
    let m = unreadable(load_text("version = 21\n\n[webcam.smoothing]\nmove_filter = \"hold\"\n").unwrap_err());
    assert!(m.contains("line 4") && m.contains("hold"), "{m}");
}

#[test]
fn the_webcam_sends_to_any_port_even_one_headstart_listens_on() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert_eq!(store.file().webcam().send_port, None);
    for port in [4242, 4249] {
        store.change(&set(Setting::WebcamSendPort(port))).unwrap();
        assert_eq!(store.file().webcam().send_port, Some(port as u16));
    }
    store.change(&set(Setting::TrackerPort(4300))).unwrap();
    store.change(&set(Setting::WebcamSendPort(4242))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26

[tracker]
port = 4300

[webcam]
send_port = 4242
"));
    assert_eq!(Store::load(path_in(&dir)).unwrap().file().webcam().send_port, Some(4242));
    store.change(&Edit::Reset { key: Key::TrackerPort }).unwrap();
    store.change(&Edit::Reset { key: Key::WebcamSendPort }).unwrap();
    assert_eq!(store.file().webcam().send_port, None);
}

#[test]
fn tracker_smoothing_reads_and_writes_and_a_missing_table_is_off_at_the_default_amount() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let v = store.file().tracker_smoothing();
    assert_eq!((v.players.as_slice(), v.amount), (&[][..], EXTERNAL_TRACKER_KNOB));
    assert_eq!((store.file().webcam().engine, store.file().webcam().smoothing), (WEBCAM_SMOOTHING.engine, WEBCAM_SMOOTHING.knob));
    for (player, on) in [(3, true), (2, true), (3, false), (8, true)] {
        store.change(&set(Setting::TrackerSmoothingPlayer { player, on })).unwrap();
    }
    store.change(&set(Setting::TrackerSmoothingAmount(0.5))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[tracker.smoothing]\nplayers = [2, 8]\namount = 0.5\n"));
    let again = Store::load(path_in(&dir)).unwrap();
    assert_eq!(again.file().tracker_smoothing().players, vec![2, 8]);
    store.change(&set(Setting::TrackerSmoothingAmount(0.75))).unwrap();
    store.change(&set(Setting::TrackerSmoothingPlayer { player: 2, on: false })).unwrap();
    store.change(&set(Setting::TrackerSmoothingPlayer { player: 8, on: false })).unwrap();
    let v = store.file().tracker_smoothing();
    assert!(v.set.players && v.players.is_empty(), "every switch off is still the player's choice");
    store.change(&Edit::Reset { key: Key::TrackerSmoothingPlayers }).unwrap();
    store.change(&Edit::Reset { key: Key::TrackerSmoothingAmount }).unwrap();
    assert_eq!(store.file().tracker, None, "a table left with nothing set is dropped");
}

#[test]
fn tracker_smoothing_refuses_a_player_out_of_range_or_twice() {
    for (text, problem) in [
        ("version = 2\n[tracker.smoothing]\nplayers = [0]\n", "numbered 1 to 8"),
        ("version = 2\n[tracker.smoothing]\nplayers = [9]\n", "numbered 1 to 8"),
        ("version = 2\n[tracker.smoothing]\nplayers = [2, 2]\n", "2 twice"),
    ] {
        let dir = temp_dir();
        std::fs::write(path_in(&dir), text).unwrap();
        let e = Store::load(path_in(&dir)).unwrap_err().to_string();
        assert!(e.contains(problem) && e.contains("line 3"), "{e}");
    }
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert!(store.change(&set(Setting::TrackerSmoothingPlayer { player: 9, on: true })).is_err());
}

#[test]
fn an_earlier_settings_json_carries_each_filter_as_itself() {
    for (engine, expected) in [("off", Engine::Off), ("one_euro", Engine::OneEuro)] {
        let dir = temp_dir();
        let legacy = dir.join("settings.json");
        std::fs::write(&legacy, format!(r#"{{"webcam": {{"camera": null, "engine": "{engine}"}}}}"#)).unwrap();
        let store = Store::load_carrying(path_in(&dir), &legacy).unwrap();
        assert_eq!(store.file().webcam().engine, expected);
        assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam.smoothing]\nengine = \"{engine}\"\n"));
    }
}

#[test]
fn an_earlier_settings_json_with_nothing_chosen_writes_no_file() {
    let dir = temp_dir();
    let legacy = dir.join("settings.json");
    std::fs::write(&legacy, r#"{"tracker_port": 4242, "auto": false, "mouse_look": {}, "webcam": {"camera": null}}"#).unwrap();
    Store::load_carrying(path_in(&dir), &legacy).unwrap();
    assert!(!path_in(&dir).exists());
}

#[test]
fn an_unreadable_earlier_settings_json_names_that_file_and_moves_aside() {
    let dir = temp_dir();
    let legacy = dir.join("settings.json");
    std::fs::write(&legacy, r#"{"tracker_port": 70000}"#).unwrap();
    let problem = Store::load_carrying(path_in(&dir), &legacy).unwrap_err();
    assert!(problem.to_string().contains("settings.json") && problem.to_string().contains("70000"), "{problem}");
    let aside = move_aside(&problem, "s").unwrap();
    assert_eq!(aside, dir.join("settings.json.unreadable-s"));
    assert!(Store::load_carrying(path_in(&dir), &legacy).is_ok());
}

#[test]
fn an_earlier_settings_json_with_an_unknown_filter_is_refused() {
    let dir = temp_dir();
    let legacy = dir.join("settings.json");
    std::fs::write(&legacy, r#"{"webcam": {"engine": "fast"}}"#).unwrap();
    let problem = Store::load_carrying(path_in(&dir), &legacy).unwrap_err().to_string();
    assert!(problem.contains("settings.json") && problem.contains("unknown variant `fast`"), "{problem}");
    assert!(!path_in(&dir).as_path().exists(), "nothing is carried from a file that does not read");
}

#[test]
fn the_bundle_id_is_tauri_s_identifier() {
    let conf: serde_json::Value = serde_json::from_str(include_str!("../../tauri.conf.json")).unwrap();
    assert_eq!(conf["identifier"], BUNDLE_ID);
}

#[test]
fn the_language_the_player_picks_is_kept_and_reset_follows_the_system() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert!(!store.view().language_set);
    for l in headstart_core::locale::languages() {
        store.change(&Edit::Set { setting: Setting::Language(l.code.clone()) }).unwrap();
        assert_eq!(written(&store), format!("{HEADER}version = 26\nlanguage = \"{}\"\n", l.code));
        assert_eq!((store.view().language, store.view().language_set), (l.code.clone(), true));
    }
    let e = store.change(&Edit::Set { setting: Setting::Language("tlh".into()) }).unwrap_err();
    assert!(matches!(&e, ChangeError::Refused { message } if message.starts_with("the language is \"tlh\"; it is one of en, zh-CN")), "{e:?}");
    store.change(&Edit::Reset { key: Key::Language }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert_eq!(store.view().language, store.view().system_language);
}

#[test]
fn a_version_9_file_reads_as_it_stands_and_takes_a_language() {
    let file = load_text("version = 9\n\n[webcam]\ncamera_tilt = false\n").unwrap();
    assert_eq!(file.language(), None);
    assert_eq!(load_text("version = 10\nlanguage = \"uk\"\n").unwrap().language(), Some("uk"));
    let m = unreadable(load_text("version = 10\nlanguage = \"xx\"\n").unwrap_err());
    assert!(m.contains("the language is \"xx\""), "{m}");
}

fn curve_edit(axis: &str, curve: &str) -> Result<Edit, serde_json::Error> {
    serde_json::from_str(&format!(r#"{{"kind":"set","setting":{{"key":"webcam_response_curve","value":{{"axis":"{axis}","curve":{curve}}}}}}}"#))
}

fn curve_of(linked: bool, pos: &[(f64, f64)], neg: &[(f64, f64)]) -> headshot::response::Curve {
    let points = |side: &[(f64, f64)]| side.iter().map(|&(x, y)| headshot::response::Point { x, y }).collect::<Vec<_>>();
    headshot::response::Curve::from_stored(linked, &points(pos), &points(neg)).unwrap()
}

#[test]
fn the_webcam_sends_every_axis_as_tracked_until_a_response_is_set_and_setting_it_even_takes_it_back() {
    use headstart_webcam::response::Axis;
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let even = AxisResponseValues { sensitivity: 1.0, sensitivity_set: false, curve: Default::default() };
    for axis in Axis::ALL {
        assert_eq!(*store.view().webcam.response.get(axis), even);
    }
    assert_eq!(*load_text("version = 17\n\n[webcam]\nshare = true\n").unwrap().webcam().response.get(Axis::Yaw), even);

    let sensitivity: Edit = serde_json::from_str(r#"{"kind":"set","setting":{"key":"webcam_response_sensitivity","value":{"axis":"yaw","value":1.5}}}"#).unwrap();
    assert!(sensitivity.touches_webcam_tuning(), "a running session takes it at once");
    store.change(&sensitivity).unwrap();
    let curve = curve_edit("yaw", r#"{"linked":false,"pos":[{"x":30,"y":90}],"neg":[{"x":10,"y":5},{"x":25.5,"y":60}]}"#).unwrap();
    assert!(curve.touches_webcam_tuning(), "a running session takes it at once");
    store.change(&curve).unwrap();
    store.change(&set(Setting::WebcamResponseCurve { axis: Axis::Z, curve: curve_of(true, &[(12.0, 30.0)], &[]) })).unwrap();
    assert_eq!(
        written(&store),
        format!("{HEADER}version = 26\n\n[webcam.response.yaw]\nsensitivity = 1.5\nlinked = false\npos = [[30.0, 90.0]]\nneg = [[10.0, 5.0], [25.5, 60.0]]\n\n[webcam.response.z]\npos = [[12.0, 30.0]]\n")
    );
    let read = Store::load(path_in(&dir)).unwrap().view().webcam.response;
    assert_eq!(read.yaw, AxisResponseValues { sensitivity: 1.5, sensitivity_set: true, curve: curve_of(false, &[(30.0, 90.0)], &[(10.0, 5.0), (25.5, 60.0)]) });
    assert_eq!(read.z.curve, curve_of(true, &[(12.0, 30.0)], &[]));
    assert_eq!(read.pitch, even);

    // Even both ways is what a missing curve is, so setting it leaves nothing in the file.
    store.change(&set(Setting::WebcamResponseCurve { axis: Axis::Yaw, curve: Default::default() })).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam.response.yaw]\nsensitivity = 1.5\n\n[webcam.response.z]\npos = [[12.0, 30.0]]\n"));
    let reset: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_response_sensitivity","axis":"yaw"}}"#).unwrap();
    assert!(reset.touches_webcam_tuning());
    store.change(&reset).unwrap();
    store.change(&set(Setting::WebcamResponseCurve { axis: Axis::Z, curve: Default::default() })).unwrap();
    assert_eq!(store.file().webcam, None);
}

#[test]
fn a_side_kept_while_both_ways_are_the_same_is_still_in_the_file() {
    use headstart_webcam::response::Axis;
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let kept = curve_of(true, &[(20.0, 40.0)], &[(25.0, 75.0)]);
    store.change(&set(Setting::WebcamResponseCurve { axis: Axis::Pitch, curve: kept })).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam.response.pitch]\npos = [[20.0, 40.0]]\nneg = [[25.0, 75.0]]\n"));
    assert_eq!(Store::load(path_in(&dir)).unwrap().view().webcam.response.pitch.curve, kept);
}

#[test]
fn a_response_the_runtime_does_not_take_as_a_curve_or_a_sensitivity_out_of_range_is_refused_from_the_page_and_in_the_file() {
    use headstart_webcam::response::Axis;
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    // JSON cannot write a number without end or one that is not a number, so the page cannot send either.
    let bad_curves = [
        ("six points", Some(r#"[{"x":1,"y":1},{"x":2,"y":2},{"x":3,"y":3},{"x":4,"y":4},{"x":5,"y":5},{"x":6,"y":6}]"#), "[[1.0, 1.0], [2.0, 2.0], [3.0, 3.0], [4.0, 4.0], [5.0, 5.0], [6.0, 6.0]]"),
        ("a point at the centre", Some(r#"[{"x":0,"y":1}]"#), "[[0.0, 1.0]]"),
        ("a point that is no further out", Some(r#"[{"x":10,"y":5},{"x":10,"y":6}]"#), "[[10.0, 5.0], [10.0, 6.0]]"),
        ("a point that gives nothing", Some(r#"[{"x":10,"y":0}]"#), "[[10.0, 0.0]]"),
        ("a point that gives less than the one before", Some(r#"[{"x":10,"y":5},{"x":20,"y":4}]"#), "[[10.0, 5.0], [20.0, 4.0]]"),
        ("a number without end", None, "[[10.0, inf]]"),
        ("not a number", None, "[[nan, 5.0]]"),
    ];
    for (what, json, toml) in bad_curves {
        for side in ["pos", "neg"] {
            if let Some(json) = json {
                assert!(curve_edit("roll", &format!(r#"{{"linked":false,"{side}":{json}}}"#)).is_err(), "an edit setting {side} to {what} was read");
            }
            let file = load_text(&format!("version = 21\n\n[webcam.response.roll]\n{side} = {toml}\n"));
            assert!(unreadable(file.expect_err(what)).contains("a side of a webcam response curve has"), "{side} with {what}");
        }
    }
    for value in [0.0, 0.09, 5.01, -1.0, f64::NAN] {
        let edit = set(Setting::WebcamResponseSensitivity { axis: Axis::X, value });
        assert!(matches!(store.change(&edit), Err(ChangeError::Refused { .. })), "a sensitivity of {value} was taken");
    }
    assert_eq!(store.file().webcam, None, "a refused edit leaves the settings as they were");
    for text in ["0.05", "6.0", "nan"] {
        let file = load_text(&format!("version = 21\n\n[webcam.response.x]\nsensitivity = {text}\n"));
        assert!(unreadable(file.expect_err(text)).contains("sensitivity"), "a sensitivity of {text} in the file");
    }
    assert!(load_text("version = 21\n\n[webcam.response.sideways]\nsensitivity = 1.0\n").is_err(), "an axis HeadStart does not know");
    for value in [0.1, 1.0, 5.0] {
        store.change(&set(Setting::WebcamResponseSensitivity { axis: Axis::X, value })).unwrap();
        assert_eq!(store.view().webcam.response.x.sensitivity, value);
    }
}

#[test]
fn a_preset_sets_the_curves_of_all_six_axes_and_leaves_their_sensitivities() {
    use headshot::response::Preset;
    use headstart_webcam::response::Axis;
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    store.change(&set(Setting::WebcamResponseSensitivity { axis: Axis::Yaw, value: 1.5 })).unwrap();
    store.change(&set(Setting::WebcamResponseSensitivity { axis: Axis::Z, value: 0.5 })).unwrap();
    store.change(&set(Setting::WebcamResponseCurve { axis: Axis::Roll, curve: curve_of(false, &[(30.0, 90.0)], &[(20.0, 20.0)]) })).unwrap();
    for preset in [Preset::LookBehind, Preset::Cockpit, Preset::Even] {
        let edit = set(Setting::WebcamResponseCurves(preset.curves()));
        assert!(edit.touches_webcam_tuning(), "a running session takes it at once");
        store.change(&edit).unwrap();
        let read = Store::load(path_in(&dir)).unwrap().view().webcam.response;
        for axis in Axis::ALL {
            assert_eq!(read.get(axis).curve, preset.curve(axis.runtime()), "{axis:?} under {}", preset.id());
        }
        assert_eq!((read.yaw.sensitivity, read.z.sensitivity, read.pitch.sensitivity), (1.5, 0.5, 1.0));
    }
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam.response.yaw]\nsensitivity = 1.5\n\n[webcam.response.z]\nsensitivity = 0.5\n"));
}

#[test]
fn resetting_an_axis_takes_its_curve_and_sensitivity_out_and_resetting_all_takes_every_axis_out() {
    use headstart_webcam::response::Axis;
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    for axis in [Axis::Yaw, Axis::Pitch] {
        store.change(&set(Setting::WebcamResponseSensitivity { axis, value: 2.0 })).unwrap();
        store.change(&set(Setting::WebcamResponseCurve { axis, curve: curve_of(true, &[(30.0, 90.0)], &[]) })).unwrap();
    }
    store.change(&set(Setting::WebcamShare(true))).unwrap();
    let one: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_response","axis":"yaw"}}"#).unwrap();
    assert!(one.touches_webcam_tuning(), "a running session takes it at once");
    store.change(&one).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nshare = true\n\n[webcam.response.pitch]\nsensitivity = 2.0\npos = [[30.0, 90.0]]\n"));
    store.change(&one).unwrap();
    let all: Edit = serde_json::from_str(r#"{"kind":"reset","key":{"key":"webcam_response_all"}}"#).unwrap();
    assert!(all.touches_webcam_tuning());
    store.change(&all).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n\n[webcam]\nshare = true\n"));
    store.change(&all).unwrap();
    assert!(store.view().webcam.share);
}

#[test]
fn a_plugin_game_is_kept_until_reset_and_a_version_19_file_reads_as_it_stands() {
    const ETS: &str = "prism3d/Euro Truck Simulator 2";
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.file().plugin_game(ETS));
    store.change(&set(Setting::PluginGame(ETS.into()))).unwrap();
    assert!(store.file().plugin_game(ETS) && !store.file().plugin_game("prism3d/American Truck Simulator"));
    assert_eq!(written(&store), format!("{HEADER}version = 26\nplugin_games = [\"{ETS}\"]\n"));
    store.change(&Edit::Reset { key: Key::PluginGame { game: ETS.into() } }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(load_text("version = 19\nnewest_first = true\n").unwrap().plugin_games.is_none());
}

#[test]
fn a_prerelease_game_is_kept_until_reset_and_a_version_20_file_reads_as_it_stands() {
    const PZ: &str = "java/Project Zomboid";
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert!(!store.file().prerelease_game(PZ));
    store.change(&set(Setting::PrereleaseGame(PZ.into()))).unwrap();
    assert!(store.file().prerelease_game(PZ) && !store.file().prerelease_game("java/Minecraft"));
    assert_eq!(written(&store), format!("{HEADER}version = 26\nprerelease_games = [\"{PZ}\"]\n"));
    store.change(&Edit::Reset { key: Key::PrereleaseGame { game: PZ.into() } }).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = 26\n"));
    assert!(load_text("version = 20\nnewest_first = true\n").unwrap().prerelease_games.is_none());
}

/// What the games read of the 3D settings; None with no file.
fn told_games(store: &Store) -> Option<String> {
    let file = store.path.with_file_name("games").join("stereo.settings");
    match std::fs::read_to_string(&file) {
        Ok(text) => Some(text),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => panic!("reading {}: {e}", file.display()),
    }
}

#[test]
fn the_games_get_no_3d_file_until_3d_is_turned_on_and_are_told_of_it_going_off() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.write_stereo().unwrap();
    store.change(&set(Setting::StereoDepth(3.0))).unwrap();
    store.change(&set(Setting::StereoEnabled(false))).unwrap();
    store.change(&Edit::Reset { key: Key::StereoEnabled }).unwrap();
    store.write_stereo().unwrap();
    let games = store.path.with_file_name("games");
    assert!(!games.exists(), "3D was never turned on");
    store.change(&set(Setting::StereoEnabled(true))).unwrap();
    let told = told_games(&store).unwrap();
    assert!(told.contains("Enabled=true\n") && told.contains("Depth=3\n"), "{told}");
    store.change(&Edit::Reset { key: Key::StereoEnabled }).unwrap();
    assert!(told_games(&store).unwrap().contains("Enabled=false\n"), "a running game reads it again");
    store.change(&set(Setting::StereoDepth(4.0))).unwrap();
    assert!(told_games(&store).unwrap().contains("Depth=4\n"));
    std::fs::write(games.join("stereo.settings"), told).unwrap();
    store.write_stereo().unwrap();
    assert!(told_games(&store).unwrap().contains("Enabled=false\n"), "3D was turned off by hand while HeadStart was closed");
}

#[test]
fn each_3d_setting_is_kept_and_told_to_the_games_until_reset() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert_eq!(store.view().stereo.values, Stereo::default());
    // The games have a file of them once 3D has been on.
    store.change(&set(Setting::StereoEnabled(true))).unwrap();
    store.change(&Edit::Reset { key: Key::StereoEnabled }).unwrap();
    for (key, value, line, told, default) in [
        ("stereo_enabled", "true", "enabled = true", "Enabled=true", "Enabled=false"),
        ("stereo_output", "\"red-cyan\"", "output = \"red-cyan\"", "Output=red-cyan", "Output=half-side-by-side"),
        ("stereo_depth", "3.25", "depth = 3.25", "Depth=3.25", "Depth=2"),
        ("stereo_pop_out", "0.2", "pop_out = 0.2", "PopOut=0.2", "PopOut=1"),
        ("stereo_hud_depth", "-1.5", "hud_depth = -1.5", "HudDepth=-1.5", "HudDepth=0"),
        ("stereo_swap_eyes", "true", "swap_eyes = true", "SwapEyes=true", "SwapEyes=false"),
    ] {
        let set: Edit = serde_json::from_str(&format!(r#"{{"kind":"set","setting":{{"key":"{key}","value":{value}}}}}"#)).unwrap();
        store.change(&set).unwrap();
        assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\n\n[stereo]\n{line}\n"));
        let games = told_games(&store).unwrap();
        assert!(games.lines().any(|l| l == told), "{key}: {games}");
        assert_eq!(Store::load(store.path.clone()).unwrap().file(), store.file());
        let field = key.strip_prefix("stereo_").unwrap();
        let view = serde_json::to_value(store.view().stereo).unwrap();
        assert_eq!(view[field].to_string(), value);
        // The page has no Reset beside a switch.
        let has_reset = !["enabled", "swap_eyes"].contains(&field);
        assert_eq!(view["set"].get(field), has_reset.then_some(&serde_json::Value::Bool(true)), "{key}");
        let reset: Edit = serde_json::from_str(&format!(r#"{{"kind":"reset","key":{{"key":"{key}"}}}}"#)).unwrap();
        store.change(&reset).unwrap();
        assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\n"));
        let games = told_games(&store).unwrap();
        assert!(games.lines().any(|l| l == default), "{key}: {games}");
        let view = serde_json::to_value(store.view().stereo).unwrap();
        assert_eq!(view["set"].get(field), has_reset.then_some(&serde_json::Value::Bool(false)), "{key}");
    }
}

fn usual_vr() -> Vr {
    Vr { enabled: false, mode: Mode::Inside, headset_tracking: true, resolution: 100, automatic_resolution: true, turn_at: 15, height: 0 }
}

#[test]
fn a_version_23_file_leaves_the_vr_resolution_to_headstart() {
    let file = load_text("version = 23\n\n[vr]\nenabled = true\nmode = \"inside\"\n").unwrap();
    assert_eq!(file.vr(), Vr { enabled: true, ..usual_vr() });
}

#[test]
fn a_version_24_file_has_the_view_turn_at_the_usual_angle() {
    let file = load_text("version = 24\n\n[vr]\nenabled = true\nresolution = 80\n").unwrap();
    assert_eq!(file.vr(), Vr { enabled: true, resolution: 80, ..usual_vr() });
}

#[test]
fn a_version_25_file_has_the_players_view_at_the_games_own_height() {
    let file = load_text("version = 25\n\n[vr]\nenabled = true\nturn_at = 20\n").unwrap();
    assert_eq!(file.vr(), Vr { enabled: true, turn_at: 20, ..usual_vr() });
}

#[test]
fn how_a_headset_shows_games_is_kept_until_reset_and_no_game_is_told_of_it() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    assert_eq!(store.file().vr(), Vr { enabled: false, mode: Mode::Inside, headset_tracking: true, ..usual_vr() });
    assert_eq!(store.file().vr_key(), "Home, Ctrl+Shift+V");
    for (key, value, line, usual) in [
        ("headset_tracking", "false", "headset_tracking = false", "true"),
        ("mode", "\"screen\"", "mode = \"screen\"", "\"inside\""),
        ("resolution", "80", "resolution = 80", "100"),
        ("automatic_resolution", "false", "automatic_resolution = false", "true"),
        ("turn_at", "0", "turn_at = 0", "15"),
        ("turn_at", "60", "turn_at = 60", "15"),
        ("height", "1", "height = 1", "0"),
        ("height", "30", "height = 30", "0"),
        ("key", "\"f9\"", "key = \"F9\"", "\"Home, Ctrl+Shift+V\""),
        ("key", "\"\"", "key = \"\"", "\"Home, Ctrl+Shift+V\""),
    ] {
        let set: Edit = serde_json::from_str(&format!(r#"{{"kind":"set","setting":{{"key":"vr_{key}","value":{value}}}}}"#)).unwrap();
        store.change(&set).unwrap();
        assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\n\n[vr]\n{line}\n"));
        assert_eq!(Store::load(store.path.clone()).unwrap().file(), store.file());
        let view = serde_json::to_value(store.view().vr).unwrap();
        assert_eq!(format!("{key} = {}", view[key]), line);
        assert_eq!(view["set"].get(key), (!["headset_tracking", "automatic_resolution"].contains(&key)).then_some(&serde_json::Value::Bool(true)));
        let reset: Edit = serde_json::from_str(&format!(r#"{{"kind":"reset","key":{{"key":"vr_{key}"}}}}"#)).unwrap();
        store.change(&reset).unwrap();
        assert_eq!(serde_json::to_value(store.view().vr).unwrap()[key].to_string(), usual);
        assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\n"));
    }
    assert!(matches!(store.change(&set(Setting::VrKey("0x24".into()))), Err(ChangeError::Refused { .. })));
    for percent in [49, 101, -100, i64::MAX] {
        assert!(matches!(store.change(&set(Setting::VrResolution(percent))), Err(ChangeError::Refused { .. })), "{percent}");
        let m = unreadable(load_text(&format!("version = {VERSION}\n\n[vr]\nresolution = {percent}\n")).unwrap_err());
        assert!(m.contains(&format!("the VR resolution is {percent}; it is from 50 to 100 percent")), "{m}");
    }
    for cm in [-1, 31, 256, i64::MAX] {
        assert!(matches!(store.change(&set(Setting::VrHeight(cm))), Err(ChangeError::Refused { .. })), "{cm}");
        let m = unreadable(load_text(&format!("version = {VERSION}\n\n[vr]\nheight = {cm}\n")).unwrap_err());
        assert!(m.contains(&format!("the VR height is {cm}; it is from 0 to 30 centimetres")), "{m}");
    }
    for degrees in [-1, 61, i64::MAX] {
        assert!(matches!(store.change(&set(Setting::VrTurnAt(degrees))), Err(ChangeError::Refused { .. })), "{degrees}");
        let m = unreadable(load_text(&format!("version = {VERSION}\n\n[vr]\nturn_at = {degrees}\n")).unwrap_err());
        assert!(m.contains(&format!("the VR turn_at is {degrees}; it is from 0 to 60 degrees")), "{m}");
    }
    assert_eq!(told_games(&store), None, "a backend refuses a file with a key it does not know");
}

#[cfg(not(windows))]
#[test]
fn no_game_is_told_of_a_headset_where_there_is_no_vr() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    store.change(&set(Setting::VrEnabled(true))).unwrap();
    assert_eq!(told_games(&store), None);
}

#[cfg(windows)]
#[test]
fn vr_and_3d_are_on_and_off_apart_and_vr_that_is_off_is_kept_as_turned_off() {
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    let told = |store: &Store| -> Vec<String> { told_games(store).unwrap().lines().filter(|l| l.starts_with("Enabled") || l.starts_with("Headset")).map(String::from).collect() };
    assert!(!store.file().vr_tried());
    store.change(&set(Setting::VrEnabled(true))).unwrap();
    assert_eq!(told(&store), ["Enabled=false", "Headset=true"]);
    store.change(&set(Setting::StereoEnabled(true))).unwrap();
    assert_eq!(told(&store), ["Enabled=true", "Headset=true"]);
    store.change(&set(Setting::VrEnabled(false))).unwrap();
    assert_eq!(told(&store), ["Enabled=true", "Headset=false"]);
    store.change(&Edit::Reset { key: Key::StereoEnabled }).unwrap();
    assert_eq!(told(&store), ["Enabled=false", "Headset=false"]);
    assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\n\n[vr]\nenabled = false\n"));
    assert!(store.file().vr_tried() && !store.view().vr.values.enabled);
}

#[test]
fn a_version_22_file_with_the_headset_among_the_displays_has_it_in_vr() {
    let read = |stereo: &str| load_text(&format!("version = 22\nauto_mode = true\n\n[stereo]\n{stereo}")).unwrap();
    let inside = read("enabled = true\noutput = \"openxr\"\ndepth = 3.0\n");
    assert_eq!(inside.vr(), Vr { enabled: true, mode: Mode::Inside, headset_tracking: true, ..usual_vr() });
    assert_eq!(inside.stereo(), Stereo { depth: 3.0, ..Stereo::default() });
    let screen = read("output = \"steamvr\"\nheadset_tracking = false\n");
    assert_eq!(screen.vr(), Vr { enabled: false, mode: Mode::Screen, headset_tracking: false, ..usual_vr() });
    assert!(!screen.vr_tried() && screen.auto_on());
    let display = read("enabled = true\noutput = \"top-bottom\"\n");
    assert_eq!(display.stereo(), Stereo { enabled: true, output: Output::TopBottom, ..Stereo::default() });
    assert!(display.vr.is_none());
    assert!(load_text("version = 23\n\n[stereo]\noutput = \"openxr\"\n").is_err());

    let path = path_in(&temp_dir());
    std::fs::write(&path, "version = 22\n\n[stereo]\nenabled = true\noutput = \"openxr\"\n").unwrap();
    let mut store = Store::load(path).unwrap();
    store.change(&set(Setting::AutoMode(true))).unwrap();
    assert_eq!(written(&store), format!("{HEADER}version = {VERSION}\nauto_mode = true\n\n[vr]\nenabled = true\nmode = \"inside\"\n"));
}

#[test]
fn a_version_21_file_reads_as_it_stands_with_3d_off() {
    assert_eq!(load_text("version = 21\nauto_mode = true\n").unwrap().stereo(), Stereo::default());
}

#[test]
fn a_3d_setting_out_of_range_is_refused_and_the_games_are_told_nothing() {
    for (line, what) in [
        ("depth = 0.1", "3D depth is 0.1; it is from 0.2 to 6"),
        ("depth = nan", "3D depth is NaN"),
        ("pop_out = 4.1", "3D pop_out is 4.1; it is from 0.2 to 4"),
        ("hud_depth = -2.1", "3D hud_depth is -2.1; it is from -2 to 2"),
        ("output = \"anaglyph\"", "unknown variant `anaglyph`"),
        ("glasses = true", "unknown field `glasses`"),
    ] {
        let m = unreadable(load_text(&format!("version = {VERSION}\n\n[stereo]\n{line}\n")).unwrap_err());
        assert!(m.contains("line 4") && m.contains(what), "{line}: {m}");
    }
    let mut store = Store::load(path_in(&temp_dir())).unwrap();
    for setting in [Setting::StereoDepth(6.5), Setting::StereoPopOut(0.0), Setting::StereoHudDepth(2.5)] {
        assert!(matches!(store.change(&set(setting.clone())), Err(ChangeError::Refused { .. })), "{setting:?}");
    }
    assert!(!store.path.exists() && told_games(&store).is_none());
}

#[test]
fn a_start_writes_the_3d_settings_the_games_lack_or_have_wrong() {
    let dir = temp_dir();
    std::fs::write(path_in(&dir), format!("version = {VERSION}\n\n[stereo]\nenabled = true\ndepth = 3.0\n")).unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let right = "[Stereo]\nEnabled=true\nOutput=half-side-by-side\nHeadset=false\nDepth=3\nPopOut=1\nHudDepth=0\nSwapEyes=false\n";
    assert_eq!(told_games(&store), None);
    store.write_stereo().unwrap();
    assert_eq!(told_games(&store).as_deref(), Some(right));
    let file = dir.join("games").join("stereo.settings");
    std::fs::write(&file, right.replace("Enabled=true", "Enabled=false")).unwrap();
    store.write_stereo().unwrap();
    assert_eq!(told_games(&store).as_deref(), Some(right));
    if cfg!(windows) {
        std::fs::write(path_in(&dir), format!("version = {VERSION}\n\n[vr]\nenabled = true\n")).unwrap();
        for before in [Some(right), None] {
            if before.is_none() {
                std::fs::remove_file(&file).unwrap();
            }
            let mut vr = Store::load(path_in(&dir)).unwrap();
            vr.write_stereo().unwrap();
            assert_eq!(told_games(&vr).unwrap(), "[Stereo]\nEnabled=false\nOutput=half-side-by-side\nHeadset=true\nDepth=2\nPopOut=1\nHudDepth=0\nSwapEyes=false\n");
        }
        store.write_stereo().unwrap();
        assert_eq!(told_games(&store).as_deref(), Some(right));
    }
    let before = std::fs::metadata(&file).unwrap().modified().unwrap();
    std::thread::sleep(std::time::Duration::from_millis(50));
    store.write_stereo().unwrap();
    assert_eq!(std::fs::metadata(&file).unwrap().modified().unwrap(), before, "one that is right is left alone");
}

#[test]
fn a_3d_change_the_games_cannot_be_told_of_is_not_made() {
    let dir = temp_dir();
    // A file where the games' folder goes makes every write there fail.
    std::fs::write(dir.join("games"), "").unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    assert!(matches!(store.change(&set(Setting::StereoEnabled(true))), Err(ChangeError::Failed { .. })));
    assert!(!store.path.exists() && !store.file().stereo().enabled);

    std::fs::write(&store.path, format!("version = {VERSION}\n\n[stereo]\nenabled = true\n")).unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let why = store.write_stereo().unwrap_err();
    assert!(why.contains("games"), "{why}");
    assert_eq!(store.view().stereo.unwritten, Some(why), "the page says so");
    assert!(matches!(store.change(&set(Setting::StereoDepth(3.0))), Err(ChangeError::Failed { .. })));
    store.change(&set(Setting::AutoMode(true))).unwrap();
    assert!(store.view().stereo.unwritten.is_some(), "a setting of another kind is kept, and settles nothing");
    std::fs::remove_file(dir.join("games")).unwrap();
    store.change(&set(Setting::StereoDepth(3.0))).unwrap();
    assert_eq!(store.view().stereo.unwritten, None);
    let told = told_games(&store).unwrap();
    assert!(told.contains("Enabled=true\n") && told.contains("Depth=3\n"), "{told}");
}

#[test]
fn a_file_that_goes_on_telling_the_games_3d_is_on_is_said_with_3d_off() {
    let dir = temp_dir();
    Store::load(path_in(&dir)).unwrap().change(&set(Setting::StereoEnabled(true))).unwrap();
    std::fs::write(path_in(&dir), format!("version = {VERSION}\n")).unwrap();
    // Windows does not replace a read-only file. Linux does, unless its folder is read-only.
    let games = dir.join("games");
    let held = if cfg!(windows) { games.join("stereo.settings") } else { games };
    let was = std::fs::metadata(&held).unwrap().permissions();
    let mut access = was.clone();
    access.set_readonly(true);
    std::fs::set_permissions(&held, access).unwrap();
    let mut store = Store::load(path_in(&dir)).unwrap();
    let why = store.write_stereo().unwrap_err();
    assert!(!store.file().stereo().enabled && told_games(&store).unwrap().contains("Enabled=true\n"));
    assert_eq!(store.view().stereo.unwritten, Some(why));
    std::fs::set_permissions(&held, was).unwrap();
    store.write_stereo().unwrap();
    assert!(told_games(&store).unwrap().contains("Enabled=false\n"));
    assert_eq!(store.view().stereo.unwritten, None);
}

#[test]
fn a_3d_change_that_settings_toml_does_not_take_is_taken_back_from_the_games() {
    let dir = temp_dir();
    let mut store = Store::load(path_in(&dir)).unwrap();
    store.change(&set(Setting::StereoEnabled(true))).unwrap();
    let (kept, told) = (written(&store), told_games(&store));
    assert!(told.is_some());
    std::fs::create_dir(dir.join("settings.toml.tmp")).unwrap();
    assert!(matches!(store.change(&set(Setting::StereoDepth(3.0))), Err(ChangeError::Failed { .. })));
    assert_eq!((written(&store), told_games(&store)), (kept, told));
}
