// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use super::controls::{with_headstart, without_headstart};
use super::*;

const CONTROLS: &str = "controls.sii";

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
        // An installed opentrack has the game say a TrackIR is on, which kept HeadStart's pose out.
        assert_eq!(line(&with, "mix trackiron "), "mix trackiron `trackir.device.active?0 & (! hstrack.on?0)`");
        assert_eq!(line(&with, "device hstrack"), "device hstrack `sdk.headstart`");
        assert_eq!(with.matches("hstrack.").count(), NAMES.len() + 1);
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
    Pc { place: Place::new(&root, game, &documents, Build::Windows), dll, plugins: root.join("bin/win_x64/plugins"), profiles, _dir: dir }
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
    assert!(!pc.place.is_in(&pc.dll).unwrap());
    assert_eq!(pc.place.set_up(&pc.dll).unwrap(), Done { profiles: 2, skipped: vec![] });
    assert!(pc.place.is_in(&pc.dll).unwrap());
    for f in [&local, &cloud] {
        assert!(std::fs::read_to_string(f).unwrap().contains("sdk.headstart"));
        assert_eq!(std::fs::read_to_string(backup_of(f)).unwrap(), before);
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
        assert!(!backup_of(f).exists());
    }
}

#[test]
fn a_profile_that_does_not_read_the_plugin_is_found_while_the_game_runs() {
    let pc = pc();
    assert_eq!(pc.place.unread().unwrap(), Some(Unread::NoControls), "no profile yet");
    let before = stock("\n", &[]);
    pc.profile("steam_profiles/41", &before);
    pc.place.set_up(&pc.dll).unwrap();
    assert_eq!(pc.place.unread().unwrap(), None);

    // A profile made since: American Truck Simulator had a folder for it and no controls.
    std::fs::create_dir_all(pc.profiles.join("steam_profiles/42")).unwrap();
    assert_eq!(pc.place.unread().unwrap(), Some(Unread::NoControls));
    let made = pc.profile("steam_profiles/42", &before);
    assert_eq!(pc.place.unread().unwrap(), Some(Unread::NoControls), "written in this run, after the game read them");
    pc.place.set_up(&pc.dll).unwrap();
    assert_eq!(pc.place.unread().unwrap(), None, "the next Play joins it");

    std::fs::write(&made, "ScsC").unwrap();
    assert_eq!(pc.place.unread().unwrap(), Some(Unread::NotUnderstood(made)));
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
    assert_eq!(pc.place.look().unwrap().profiles, 1);
    assert_eq!(std::fs::read_to_string(&good).unwrap(), before, "a look changes nothing");
    let done = pc.place.set_up(&pc.dll).unwrap();
    assert_eq!((done.profiles, done.skipped.len()), (1, 1));
    assert_eq!(done.skipped[0].0, old);
    assert_eq!(std::fs::read_to_string(&old).unwrap(), "ScsC");
    assert_eq!(pc.place.look().unwrap(), done);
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
    assert!(!pc.plugins.exists(), "the plugin is out, whatever became of the lines");
    assert!(backup_of(&file).exists() && pc.place.holds_any(&pc.dll).unwrap(), "the lines can be tried again");
}

/// Holds a DLL as a game that loaded it does: it can be renamed and not deleted.
#[cfg(windows)]
#[test]
fn a_loaded_plugin_is_moved_to_where_nothing_loads_it() {
    use std::os::windows::ffi::OsStrExt;
    extern "system" {
        fn LoadLibraryW(name: *const u16) -> *mut std::ffi::c_void;
        fn FreeLibrary(module: *mut std::ffi::c_void) -> i32;
    }
    let pc = pc();
    let system = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32/version.dll");
    std::fs::copy(system, &pc.dll).unwrap();
    pc.place.set_up(&pc.dll).unwrap();
    let plugin = pc.plugins.join(DLL);
    let wide: Vec<u16> = plugin.as_os_str().encode_wide().chain([0]).collect();
    let module = unsafe { LoadLibraryW(wide.as_ptr()) };
    assert!(!module.is_null());

    assert!(pc.place.take_out(&pc.dll).is_err(), "a loaded DLL cannot be deleted");
    pc.place.set_aside(&pc.dll).unwrap();
    assert!(!pc.place.is_in(&pc.dll).unwrap() && pc.place.holds_any(&pc.dll).unwrap());
    let left: Vec<_> = std::fs::read_dir(&pc.plugins).unwrap().map(|e| e.unwrap().file_name()).collect();
    assert_eq!(left, [ASIDE]);
    assert!(!Path::new(ASIDE).extension().is_some_and(|e| e.eq_ignore_ascii_case("dll")));
    assert!(process::module_names(std::process::id()).unwrap().iter().any(|m| m.eq_ignore_ascii_case(DLL)), "the game still shows it by its name");

    unsafe { FreeLibrary(module) };
    pc.place.take_out(&pc.dll).unwrap();
    assert!(!pc.plugins.exists() && !pc.place.holds_any(&pc.dll).unwrap());
}

/// By another process: a program this one had open to write cannot be started while a child another
/// test is starting still holds it.
#[cfg(target_os = "linux")]
fn copy_shell(to: &Path) {
    assert!(std::process::Command::new("cp").args(["-L", "/bin/sh"]).arg(to).status().unwrap().success());
}

/// The Linux version as it runs from a Steam library: a shell stands in for the game, with the
/// plugin loaded.
#[cfg(target_os = "linux")]
#[test]
fn a_game_s_own_linux_version_takes_the_linux_plugin() {
    use std::process::Command;
    let dir = tempfile::tempdir().unwrap();
    let bin = dir.path().join("steamapps/common/Trucks/bin/linux_x64");
    std::fs::create_dir_all(&bin).unwrap();
    let game = game_of("amtrucks.exe").unwrap();
    let place = Place::new(bin.parent().and_then(Path::parent).unwrap(), game, &dir.path().join("share"), Build::Linux);
    let dll = dir.path().join(DLL);
    let library = Build::Linux.plugin(&dll);
    let maps = std::fs::read_to_string("/proc/self/maps").unwrap();
    let any = maps.lines().filter_map(|l| l.split_whitespace().nth(5)).find(|p| p.contains("/libgcc_s")).unwrap();
    std::fs::copy(any, &library).unwrap();
    let controls = dir.path().join("share/American Truck Simulator/profiles/41/controls_linux.sii");
    std::fs::create_dir_all(controls.parent().unwrap()).unwrap();
    let before = stock("\n", &[]);
    std::fs::write(&controls, &before).unwrap();
    // The Windows version's, which the Linux one does not read.
    let windows = controls.with_file_name(CONTROLS);
    std::fs::write(&windows, &before).unwrap();
    assert_eq!(place.set_up(&library).unwrap(), Done { profiles: 1, skipped: vec![] });
    let plugin = bin.join("plugins").join(LIBRARY);
    assert!(plugin.is_file());
    assert!(std::fs::read_to_string(&controls).unwrap().contains("sdk.headstart"));
    assert_eq!(std::fs::read_to_string(&windows).unwrap(), before);

    let exe = bin.join("amtrucks");
    copy_shell(&exe);
    let mut child = Command::new(&exe).args(["-c", "read x"]).env("LD_PRELOAD", &plugin).stdin(std::process::Stdio::piped()).spawn().unwrap();
    let pid = child.id();
    let look = || -> Result<_, String> {
        let s = |e: crate::Error| e.to_string();
        // It is mapped once the loader has run.
        let until = std::time::Instant::now() + std::time::Duration::from_secs(10);
        while plugin_in(pid).ok() != Some(Plugin::In) && std::time::Instant::now() < until {
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
        let windows_name = process::exe_path(pid).map_err(s)?;
        let beside = is_beside(pid, &windows_name, &dll).map_err(|e| e.to_string())?;
        let is_running = running().map_err(s)?.contains(&(pid, game));
        let loaded = || Ok::<_, String>((plugin_in(pid).map_err(s)?, process::loaded_backend(pid).map_err(s)?));
        let in_place = loaded()?;
        place.set_aside(&library).map_err(|e| e.to_string())?;
        let told = process::steam_native_programs(|_, _| false).map_err(s)?.iter().any(|p| p.pid == pid);
        Ok((windows_name, beside, is_running, in_place, loaded()?, told))
    };
    let looked = look();
    child.kill().unwrap();
    child.wait().unwrap();
    let (windows_name, beside, is_running, in_place, aside, told) = looked.unwrap();
    assert_eq!(windows_name, bin.join("amtrucks.exe"));
    assert!(beside && is_running);
    assert_eq!(in_place, (Plugin::In, Some(plugin)));
    assert_eq!(aside, (Plugin::In, Some(bin.join("plugins").join(ASIDE))));
    assert!(!told, "nobody is told it has no head tracking");
    place.take_out(&library).unwrap();
    assert!(!bin.join("plugins").exists());
    assert_eq!(std::fs::read_to_string(&controls).unwrap(), before);
}

/// Linux shows a mapped file by the name it has now, where Windows keeps the one it was loaded by.
#[cfg(target_os = "linux")]
#[test]
fn a_plugin_moved_aside_is_still_seen_in_the_game() {
    use std::io::Read;
    use std::os::unix::process::CommandExt;
    use std::process::{Command, Stdio};
    let pc = pc();
    let maps = std::fs::read_to_string("/proc/self/maps").unwrap();
    let library = maps.lines().filter_map(|l| l.split_whitespace().nth(5)).find(|p| p.contains("/libgcc_s")).unwrap();
    std::fs::copy(library, &pc.dll).unwrap();
    pc.place.set_up(&pc.dll).unwrap();
    let plugin = pc.place.plugin(&pc.dll);
    // A shell stands in for the game: named as Wine's loader, started by the game's Windows path
    // and with the plugin loaded. Its first line says it is up, and it then waits for its input.
    let wine = pc.plugins.with_file_name("wine64");
    copy_shell(&wine);
    let mut game = Command::new(&wine)
        .arg0(r"Z:\game\bin\win_x64\eurotrucks2.exe")
        .args(["-c", "echo; read x"])
        .env("LD_PRELOAD", &plugin)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    game.stdout.as_mut().unwrap().read_exact(&mut [0]).unwrap();
    let seen = || (plugin_in(game.id()).map_err(|e| e.to_string()), process::module_path(game.id(), DLL).map_err(|e| e.to_string()));
    let before = seen();
    pc.place.set_aside(&pc.dll).unwrap();
    let after = seen();
    game.kill().unwrap();
    game.wait().unwrap();
    assert_eq!(before, (Ok(Plugin::In), Ok(Some(plugin))));
    assert_eq!(after, (Ok(Plugin::In), Ok(Some(pc.plugins.join(ASIDE)))));
}

#[cfg(not(windows))]
#[test]
fn a_game_s_documents_are_in_its_proton_prefix() {
    let root = Path::new("/games/steamapps/common/Euro Truck Simulator 2");
    assert_eq!(documents(root, Some(227300)).unwrap(), Path::new("/games/steamapps/compatdata/227300/pfx/drive_c/users/steamuser/Documents"));
    assert!(documents(root, None).is_err());
}

#[test]
fn the_plugin_is_withdrawn_from_a_closed_game_and_from_a_running_one() {
    let pc = pc();
    let before = stock("\n", &[]);
    let file = pc.profile("profiles/41", &before);
    pc.place.set_up(&pc.dll).unwrap();
    let set_up = std::fs::read_to_string(&file).unwrap();
    for _ in 0..2 {
        pc.place.withdraw(&pc.dll, true).unwrap();
        assert!(!pc.place.is_in(&pc.dll).unwrap() && pc.plugins.join(ASIDE).is_file());
    }
    assert_eq!(std::fs::read_to_string(&file).unwrap(), set_up, "a running game writes its controls itself");
    pc.place.withdraw(&pc.dll, false).unwrap();
    assert!(!pc.plugins.exists());
    assert_eq!(std::fs::read_to_string(&file).unwrap(), before);
}

#[test]
fn lines_left_without_the_plugin_are_found_and_taken_out() {
    let pc = pc();
    let before = stock("\n", &[]);
    let file = pc.profile("profiles/41", &before);
    assert!(!pc.place.holds_any(&pc.dll).unwrap());
    pc.place.set_up(&pc.dll).unwrap();
    std::fs::remove_file(pc.plugins.join(DLL)).unwrap();
    assert!(pc.place.holds_any(&pc.dll).unwrap());
    pc.place.take_out(&pc.dll).unwrap();
    assert_eq!(std::fs::read_to_string(&file).unwrap(), before);
    assert!(!pc.place.holds_any(&pc.dll).unwrap());
}

#[test]
fn the_backup_stays_beside_controls_that_were_cut_short() {
    let pc = pc();
    let before = stock("\n", &[]);
    let file = pc.profile("profiles/41", &before);
    pc.place.set_up(&pc.dll).unwrap();
    std::fs::write(&file, "").unwrap();
    pc.place.take_out(&pc.dll).unwrap();
    assert_eq!(std::fs::read_to_string(backup_of(&file)).unwrap(), before);
}

#[test]
fn headstart_never_loads_the_plugin_into_a_game_itself() {
    assert!(check_not_plugin(Path::new("C:/x/universalheadtracking.prism3d.dll")).is_err());
    assert!(check_not_plugin(Path::new("/x/UniversalHeadTracking.Prism3D.so")).is_err());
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
        assert_eq!(with.matches("hstrack.").count(), NAMES.len() + 1, "{f}");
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
    assert!(!is_beside(std::process::id(), &exe, &pc.dll).unwrap());
    pc.place.set_up(&pc.dll).unwrap();
    assert!(is_beside(std::process::id(), &exe, &pc.dll).unwrap());
}

/// The set-up is kept under `Game::name`, and Play looks it up under the profile's name.
#[test]
fn the_shipped_profiles_are_the_games_that_take_the_plugin() {
    let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/prism3d/profiles");
    let mut profiles: Vec<_> = crate::catalog::read_profiles(&dir).unwrap().into_iter().map(|p| (p.name, p.exes)).collect();
    let mut games: Vec<_> = GAMES.iter().map(|g| (g.name().to_string(), vec![g.exe.to_string()])).collect();
    profiles.sort();
    games.sort();
    assert_eq!(profiles, games);
}

#[test]
fn the_game_s_log_says_whether_it_has_taken_up_a_profile_and_loaded_the_plugin() {
    let start = "00:00:03.980 : loading 'other' 'x'\n00:00:04.030 : Profile type: PC_steam_cloud\n";
    let chosen = "00:00:04.064 : Set profile finished: 'Someone'\n";
    let ours = "00:00:04.600 : loading 'UniversalHeadTracking.Prism3D' '/plugins/UniversalHeadTracking.Prism3D.so'\n";
    assert_eq!(taken_up(start), None);
    assert_eq!(taken_up(&format!("{start}{chosen}")), Some(Loaded::NotYet));
    assert_eq!(taken_up(&format!("{start}{chosen}00:00:04.600 : loading 'other' 'y'\n")), Some(Loaded::NotYet));
    assert_eq!(taken_up(&format!("{start}{chosen}{ours}")), Some(Loaded::Yes));
}

#[test]
fn a_log_from_the_run_before_says_nothing_of_this_one() {
    let dir = tempfile::tempdir().unwrap();
    let documents = dir.path().join("docs");
    let game = &GAMES[0];
    let place = Place::new(dir.path(), game, &documents, Build::Windows);
    assert_eq!(place.profile_taken_up(Duration::ZERO).unwrap(), None, "no log yet");
    std::fs::create_dir_all(&place.documents).unwrap();
    let log = place.documents.join("game.log.txt");
    std::fs::write(&log, "00:00:04.064 : Set profile finished: 'Someone'\n").unwrap();
    assert_eq!(place.profile_taken_up(Duration::from_secs(5)).unwrap(), Some(Loaded::NotYet));
    let before = std::time::SystemTime::now() - Duration::from_secs(60);
    std::fs::File::options().write(true).open(&log).unwrap().set_modified(before).unwrap();
    assert_eq!(place.profile_taken_up(Duration::from_secs(5)).unwrap(), None);
}
