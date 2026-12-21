// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use super::controls::{with_headstart, without_headstart};
use super::*;

const NAMES: &[&str] =
    &["on", "yaw", "pitch", "roll", "x", "y", "z", "wmon", "wmyaw", "wmpitc", "wmroll", "wmx", "wmy", "wmz"];

/// A controls file laid out as the games write theirs, with `extra` lines after the ones used here.
fn stock(end: &str, extra: &[&str]) -> String {
    let mut lines = vec!["device keyboard `sys.keyboard`".to_string(), "constant c_ht_on 1.000000".into()];
    lines.extend(["trackiron `trackir.device.active?0`", "hmdon ``", "eyeposon `0`"].map(|m| format!("mix {m}")));
    lines.extend(NAMES.iter().map(|n| format!("mix headtr{n} `sel(trackiron, own_{n}, 0)`")));
    lines.extend(extra.iter().map(|l| l.to_string()));
    let listed: Vec<String> = lines.iter().enumerate().map(|(i, l)| format!(" config_lines[{i}]: \"{l}\"")).collect();
    ["SiiNunit", "{", "input_config : _nameless.1 {", " version: 1"]
        .into_iter()
        .map(str::to_string)
        .chain([format!(" config_lines: {}", lines.len())])
        .chain(listed)
        .chain(["}", "", "}", ""].map(str::to_string))
        .collect::<Vec<_>>()
        .join(end)
}

fn line<'a>(text: &'a str, start: &str) -> &'a str {
    text.lines().find_map(|l| l.split_once("]: \"").filter(|(_, r)| r.starts_with(start)).map(|(_, r)| r.trim_end_matches('"'))).unwrap()
}

#[test]
fn the_head_tracking_lines_read_the_plugin_and_come_back_as_they_were() {
    for end in ["\r\n", "\n"] {
        let before = stock(end, &["mix horn `keyboard.h?0`"]);
        let with = with_headstart(&before).unwrap();
        assert_eq!(line(&with, "mix headtron "), "mix headtron `sel(trackiron, own_on, 0) | hstrack.on?0`");
        assert_eq!(
            line(&with, "mix headtrwmpitc "),
            "mix headtrwmpitc `sel(trackiron, own_wmpitc, 0) + sel(trackiron | hmdon | eyeposon, 0, hstrack.pitch?0)`"
        );
        assert_eq!(line(&with, "device hstrack"), "device hstrack `sdk.headstart`");
        assert_eq!(with.matches("hstrack.").count(), NAMES.len());
        assert!(with.contains(&format!(" config_lines: 21{end}")), "{with}");
        assert_eq!(with.matches(end).count(), with.matches('\n').count());
        assert_eq!(with_headstart(&with).unwrap(), with, "a second time changes nothing");
        assert_eq!(without_headstart(&with).unwrap(), before);
        assert_eq!(without_headstart(&before).unwrap(), before);
    }
}

#[test]
fn what_the_game_and_the_player_changed_since_stays() {
    let with = with_headstart(&stock("\r\n", &["mix horn `keyboard.h?0`"])).unwrap();
    // The game puts the device line with the others, so every line after it has another number.
    let mut lines: Vec<String> =
        with.lines().filter_map(|l| l.split_once("]: \"").map(|(_, r)| r.trim_end_matches('"').replace("keyboard.h", "keyboard.j"))).collect();
    let device = lines.pop().unwrap();
    lines.insert(1, device);
    let listed: String = lines.iter().enumerate().map(|(i, l)| format!(" config_lines[{i}]: \"{l}\"\r\n")).collect();
    let saved = format!("SiiNunit\r\n{{\r\n config_lines: {}\r\n{listed}}}\r\n", lines.len());
    let out = without_headstart(&saved).unwrap();
    assert!(!out.contains("hstrack"), "{out}");
    assert_eq!(line(&out, "mix horn"), "mix horn `keyboard.j?0`");
    assert!(out.contains(" config_lines[19]: \"mix horn") && out.contains(" config_lines: 20\r\n"), "{out}");
}

#[test]
fn a_controls_file_that_is_not_understood_is_refused() {
    let good = stock("\n", &[]);
    for (text, why) in [
        ("BSII\u{1}".to_string(), "plain text"),
        ("SiiNunit\n{\n}\n".to_string(), "no config_lines"),
        (good.replace("config_lines: 19", "config_lines: 40"), "belongs"),
        (good.replace("mix headtrwmz ", "mix other "), "headtrwmz"),
        (good.replace("mix hmdon ", "mix other "), "hmdon"),
        (good.replace("mix headtrx `sel(trackiron, own_x, 0)`", "mix headtrx ``"), "headtrx line is empty"),
    ] {
        let e = with_headstart(&text).unwrap_err();
        assert!(e.contains(why), "{e}");
    }
}

struct Pc {
    _dir: tempfile::TempDir,
    place: Place,
    dll: PathBuf,
    plugins: PathBuf,
    profiles: PathBuf,
}

fn pc() -> Pc {
    let dir = tempfile::tempdir().unwrap();
    let game = game_of("EuroTrucks2.exe").unwrap();
    let (root, documents) = (dir.path().join("game"), dir.path().join("Documents"));
    std::fs::create_dir_all(root.join("bin/win_x64")).unwrap();
    let dll = dir.path().join("UniversalHeadTracking.Prism3D.dll");
    std::fs::write(&dll, "plugin 1").unwrap();
    let profiles = documents.join("Euro Truck Simulator 2");
    std::fs::create_dir_all(&profiles).unwrap();
    Pc { place: Place::new(&root, game, &documents), dll, plugins: root.join("bin/win_x64/plugins"), profiles, _dir: dir }
}

impl Pc {
    fn profile(&self, folder: &str, text: &str) -> PathBuf {
        let dir = self.profiles.join(folder);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join(CONTROLS), text).unwrap();
        dir.join(CONTROLS)
    }
}

#[test]
fn a_game_is_set_up_kept_up_to_date_and_put_back() {
    let pc = pc();
    let before = stock("\r\n", &[]);
    let local = pc.profile("profiles/41", &before);
    let cloud = pc.profile("steam_profiles/42", &before);
    let old = pc.profile("steam_profiles(1.58.1.4s).bak/42", &before);
    assert!(!pc.place.is_set_up(&pc.dll).unwrap());
    assert_eq!(pc.place.set_up(&pc.dll).unwrap(), Done { profiles: 2, skipped: vec![] });
    assert!(pc.place.is_set_up(&pc.dll).unwrap());
    for f in [&local, &cloud] {
        assert!(std::fs::read_to_string(f).unwrap().contains("sdk.headstart"));
        assert_eq!(std::fs::read_to_string(f.with_file_name(BACKUP)).unwrap(), before);
    }
    assert_eq!(std::fs::read_to_string(&old).unwrap(), before, "the game's own backups are left alone");

    // A new HeadStart, and a game profile made since.
    std::fs::write(&pc.dll, "plugin 2").unwrap();
    let made = pc.profile("profiles/43", &before);
    assert_eq!(pc.place.set_up(&pc.dll).unwrap(), Done { profiles: 3, skipped: vec![] });
    assert_eq!(std::fs::read_to_string(pc.plugins.join("UniversalHeadTracking.Prism3D.dll")).unwrap(), "plugin 2");

    pc.place.take_out(&pc.dll).unwrap();
    assert!(!pc.plugins.exists());
    for f in [&local, &cloud, &made] {
        assert_eq!(std::fs::read_to_string(f).unwrap(), before);
        assert!(!f.with_file_name(BACKUP).exists());
    }
}

#[test]
fn another_plugin_stays() {
    let pc = pc();
    std::fs::create_dir_all(&pc.plugins).unwrap();
    std::fs::write(pc.plugins.join("other.dll"), "x").unwrap();
    pc.place.set_up(&pc.dll).unwrap();
    pc.place.take_out(&pc.dll).unwrap();
    assert!(pc.plugins.join("other.dll").is_file());
    assert_eq!(std::fs::read_dir(&pc.plugins).unwrap().count(), 1);
}

#[test]
fn a_controls_file_that_cannot_be_changed_is_named_and_left_alone() {
    let pc = pc();
    let before = stock("\n", &[]);
    let good = pc.profile("profiles/41", &before);
    let old = pc.profile("profiles/42", "ScsC");
    let done = pc.place.set_up(&pc.dll).unwrap();
    assert_eq!((done.profiles, done.skipped.len()), (1, 1));
    assert_eq!(done.skipped[0].0, old);
    assert_eq!(std::fs::read_to_string(&old).unwrap(), "ScsC");
    assert_eq!(pc.place.not_understood().unwrap(), std::slice::from_ref(&old));
    // It holds nothing of HeadStart's, so it does not keep the plugin in the game.
    pc.place.take_out(&pc.dll).unwrap();
    assert_eq!(std::fs::read_to_string(&good).unwrap(), before);
    assert_eq!(std::fs::read_to_string(&old).unwrap(), "ScsC");
    assert!(!pc.plugins.exists());
}

#[test]
fn lines_changed_by_something_else_are_neither_doubled_nor_forgotten() {
    let pc = pc();
    let file = pc.profile("profiles/41", &stock("\n", &[]));
    pc.place.set_up(&pc.dll).unwrap();
    let changed = std::fs::read_to_string(&file).unwrap().replace("hstrack.yaw?0", "hstrack.yaw?0 * 2");
    std::fs::write(&file, &changed).unwrap();
    assert_eq!(pc.place.set_up(&pc.dll).unwrap().skipped.len(), 1);
    assert_eq!(pc.place.take_out(&pc.dll).unwrap_err().key, "plugin.controls_left");
    assert_eq!(std::fs::read_to_string(&file).unwrap(), changed);
    assert!(file.with_file_name(BACKUP).exists() && pc.place.is_set_up(&pc.dll).unwrap(), "Remove can be tried again");
}

#[test]
fn headstart_never_loads_the_plugin_into_a_game_itself() {
    assert!(check_not_plugin(Path::new("C:/x/universalheadtracking.prism3d.dll")).is_err());
    assert!(check_not_plugin(Path::new("C:/x/UniversalHeadTracking.Unreal.dll")).is_ok());
    let manifest = std::fs::read_to_string(concat!(env!("CARGO_MANIFEST_DIR"), "/../../native/prism3d/manifest.toml")).unwrap();
    let manifest: toml::Table = toml::from_str(&manifest).unwrap();
    assert_eq!((manifest["name"].as_str(), manifest["dll"].as_str()), (Some(BACKEND), Some(DLL)));
}

/// The real controls files named in HEADSTART_SCS_CONTROLS, semicolons between, go there and back.
#[test]
fn a_real_controls_file_goes_there_and_back() {
    let Ok(files) = std::env::var("HEADSTART_SCS_CONTROLS") else { return };
    for f in files.split(';') {
        let before = std::fs::read_to_string(f).unwrap();
        let with = with_headstart(&before).unwrap();
        assert_eq!(with.matches("hstrack.").count(), NAMES.len(), "{f}");
        assert_eq!(without_headstart(&with).unwrap(), before, "{f}");
    }
}

#[test]
fn a_running_game_is_joined_only_with_the_plugin_in_and_truckersmp_out() {
    let among = |m: &[&str]| plugin_among(&m.iter().map(|s| s.to_string()).collect::<Vec<_>>());
    assert_eq!(among(&["eurotrucks2.exe"]), Plugin::Out);
    assert_eq!(among(&["eurotrucks2.exe", "UniversalHeadTracking.Prism3D.dll"]), Plugin::In);
    for theirs in ["core_ets2mp.dll", "CORE_ATSMP.DLL"] {
        let stands = among(&["eurotrucks2.exe", "UniversalHeadTracking.Prism3D.dll", theirs]);
        assert_eq!(stands, Plugin::Refused(msg!("guard.refused.truckersmp")));
    }
}

#[test]
fn the_plugin_is_looked_for_beside_the_executable() {
    let pc = pc();
    let exe = pc.plugins.with_file_name("eurotrucks2.exe");
    assert!(!is_beside(&exe, &pc.dll).unwrap());
    pc.place.set_up(&pc.dll).unwrap();
    assert!(is_beside(&exe, &pc.dll).unwrap());
}
