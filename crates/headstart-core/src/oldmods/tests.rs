// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::collections::BTreeSet;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use sha2::{Digest, Sha256};

use super::disk::join;
#[cfg(windows)]
use super::plan::root_for;
use super::plan::{find_in, Places, Step};
use super::table::{parse, table, Role, Table, TABLE_JSON};
use super::uninstall::{timestamp, uninstall};

pub(super) const LOADER_HASH_OF: &[u8] = b"ultimate asi loader bytes";

pub(super) fn sha(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

/// A table of two mods shaped as the generator writes them: an ASI mod whose loader goes in as
/// dinput8.dll over a backup, and a BepInEx mod.
fn fixture_table() -> Table {
    let text = serde_json::json!({
        "schema": 2,
        "mods": [
            {
                "repo": "demo-headtracking",
                "name": "Demo Head Tracking",
                "game": "Demo",
                "exe": "Binaries/Win64/Demo.exe",
                "strategy": "AsiLoader",
                "files": [
                    { "path": "Binaries/Win64/CameraUnlock.ini", "role": "config" },
                    { "path": "Binaries/Win64/DemoHeadTracking.asi", "role": "plugin" },
                    { "path": "Binaries/Win64/DemoHeadTracking.log", "role": "leftover" },
                    { "path": "Binaries/Win64/DemoHeadTracking.pdb", "role": "plugin" },
                    { "path": "Binaries/Win64/HeadTracking.log", "role": "plugin" },
                    { "path": "Binaries/Win64/dinput8.dll", "role": "proxy", "backup": true },
                    { "path": "Binaries/Win64/tobii_gameintegration_x64.dll", "role": "proxy", "backup": true },
                    { "path": "Binaries/Win64/tobii_gameintegration_x64_real.dll", "role": "plugin" }
                ],
                "loaders": [],
                "unsupported": []
            },
            {
                "repo": "pond-headtracking",
                "name": "Pond Head Tracking",
                "game": "Pond",
                "exe": "Pond.exe",
                "strategy": "BepInEx5",
                "files": [
                    { "path": "BepInEx/config/CameraUnlock.ini", "role": "config" },
                    { "path": "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll", "role": "plugin" },
                    { "path": "BepInEx/plugins/PondHeadTracking.dll", "role": "plugin" }
                ],
                "loaders": [{
                    "kind": "BepInEx5",
                    "detect": ["BepInEx/core/BepInEx.dll"],
                    "files": [
                        { "path": "BepInEx/core/BepInEx.dll", "sha256": sha(b"bepinex") },
                        { "path": "bin/tool.dll", "sha256": sha(b"tool") },
                        { "path": "changelog.txt", "sha256": sha(b"BepInEx changelog") },
                        { "path": "doorstop_config.ini", "sha256": sha(b"[General]") },
                        { "path": "winhttp.dll", "sha256": sha(b"doorstop") }
                    ]
                }],
                "unsupported": []
            },
            {
                "repo": "lua-headtracking",
                "name": "Lua Head Tracking",
                "game": "Lua",
                "exe": "Lua/Binaries/Win64/Lua-Win64-Shipping.exe",
                "strategy": "UE4SS",
                "files": [
                    { "path": "Lua/Binaries/Win64/Mods/HeadTracking/Scripts/main.lua", "role": "plugin" },
                    { "path": "Lua/Binaries/Win64/Mods/HeadTracking/config.json", "role": "config" }
                ],
                "loaders": [],
                "unsupported": ["installed through UE4SS"]
            }
        ],
        "builds": {
            sha(b"pond build"): "pond-headtracking/release/PondHeadTracking.dll",
            sha(b"-- main.lua"): "lua-headtracking/release/Lua-installer.zip!mod/Scripts/main.lua"
        },
        "vendored": { sha(LOADER_HASH_OF): "demo-headtracking/vendor/ultimate-asi-loader/dinput8.dll" }
    });
    parse(&text.to_string()).unwrap()
}

/// The start of a 64-bit executable: enough for Headstart to read its machine.
pub(super) fn pe64() -> Vec<u8> {
    let mut b = vec![0u8; 0x100];
    b[..2].copy_from_slice(b"MZ");
    b[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
    b[0x80..0x84].copy_from_slice(b"PE\0\0");
    b[0x84..0x86].copy_from_slice(&0x8664u16.to_le_bytes());
    b
}

pub(super) fn write(root: &Path, rel: &str, bytes: &[u8]) {
    let p = join(root, rel);
    fs::create_dir_all(p.parent().unwrap()).unwrap();
    fs::write(p, bytes).unwrap();
}

pub(super) struct Game {
    dir: tempfile::TempDir,
}

impl Game {
    pub(super) fn new() -> Self {
        Game { dir: tempfile::tempdir().unwrap() }
    }
    pub(super) fn root(&self) -> PathBuf {
        self.dir.path().join("game")
    }
    pub(super) fn receipts(&self) -> PathBuf {
        self.dir.path().join("receipts")
    }
    pub(super) fn keep(&self) -> PathBuf {
        self.dir.path().join("kept")
    }
    /// The roaming app data folder, where Outer Wilds Mod Manager keeps OWML.
    pub(super) fn roaming(&self) -> PathBuf {
        self.dir.path().join("roaming")
    }
    /// BeamNG's user folder.
    pub(super) fn beamng(&self) -> PathBuf {
        self.dir.path().join("beamng-user")
    }
    pub(super) fn places(&self) -> Places {
        Places { roaming: self.roaming(), beamng: self.beamng() }
    }
    pub(super) fn has(&self, rel: &str) -> bool {
        join(&self.root(), rel).exists()
    }
    pub(super) fn read(&self, rel: &str) -> Vec<u8> {
        fs::read(join(&self.root(), rel)).unwrap()
    }
}

fn demo_exe(g: &Game) -> PathBuf {
    write(&g.root(), "Binaries/Win64/Demo.exe", &pe64());
    join(&g.root(), "Binaries/Win64/Demo.exe")
}

/// The state file the shared installer leaves when it put an ASI loader in.
fn asi_state(g: &Game) {
    write(&g.root(), "Binaries/Win64/.headtracking-state.json", "\u{feff}{\"framework\":{\"type\":\"ASILoader\",\"installed_by_us\":true}}".as_bytes());
}

#[test]
fn the_checked_in_table_parses_and_matches_its_schema() {
    let t = parse(TABLE_JSON).unwrap();
    assert!(t.mods.len() > 100, "{} mods", t.mods.len());
    assert!(t.builds.len() > 100, "{} builds", t.builds.len());
    assert!(!t.vendored.is_empty());
    let mut repos = BTreeSet::new();
    for m in &t.mods {
        assert!(repos.insert((&m.repo, &m.exe)), "{} twice for {}", m.repo, m.exe);
        assert!(m.files.iter().any(|f| f.role == Role::Plugin || f.role == Role::Proxy) || m.owml.is_some() || m.beamng.is_some(), "{} loads nothing", m.repo);
        // Headstart takes every old mod out itself.
        assert!(m.unsupported.is_empty(), "{} for {}: {:?}", m.repo, m.exe, m.unsupported);
    }
    assert!(std::ptr::eq(table(), table()));
    // The Pathless's Lua mod is known by the shipping executable Headstart's profile names.
    let pathless = t.mods.iter().find(|m| m.repo == "the-pathless-headtracking").expect("the Pathless is in the table");
    assert_eq!(pathless.exe, "Pathless/Binaries/Win64/Pathless-Win64-Shipping.exe");
    assert!(pathless.files.iter().any(|f| f.path.ends_with("Scripts/main.lua")), "{:?}", pathless.files);
}

/// Mass Effect Legendary Edition's mod goes into each game's own folder, where none of them
/// runs from the launcher games.json names.
#[test]
fn the_checked_in_table_finds_a_mod_beside_each_of_several_games_it_serves() {
    let g = Game::new();
    for n in 1..=3 {
        let dir = format!("Game/ME{n}/Binaries/Win64");
        write(&g.root(), &format!("{dir}/MassEffect{n}.exe"), &pe64());
        write(&g.root(), &format!("{dir}/MassEffectLEHeadTracking.asi"), b"plugin");
    }
    for n in 1..=3 {
        let dir = format!("Game/ME{n}/Binaries/Win64");
        let exe = join(&g.root(), &format!("{dir}/MassEffect{n}.exe"));
        let found = find_in(table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the mod is found");
        assert_eq!(found.repos, ["mass-effect-legendary-edition-headtracking"]);
        assert_eq!(found.root, g.root());
        assert_eq!(found.loads, [format!("{dir}/MassEffectLEHeadTracking.asi")], "only what loads into this game");
        assert!(found.unsupported.is_empty() && found.blocked.is_empty(), "{found:#?}");
        uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
        assert!(!g.has(&format!("{dir}/MassEffectLEHeadTracking.asi")));
    }
}

#[test]
fn an_asi_mod_comes_out_and_the_games_dll_comes_back_from_its_backup() {
    let g = Game::new();
    let exe = demo_exe(&g);
    let original = b"the game's own dinput8".to_vec();
    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/dinput8.dll.lopari-backup", &original);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin with CameraUnlock inside");
    write(&g.root(), "Binaries/Win64/CameraUnlock.ini", b"[CameraUnlock]");
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.log", b"log");

    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the mod is found");
    assert_eq!(found.names, vec!["Demo Head Tracking"]);
    assert_eq!(found.root, g.root());
    assert_eq!(found.loads, vec!["Binaries/Win64/DemoHeadTracking.asi", "Binaries/Win64/dinput8.dll"]);
    assert!(found.unsupported.is_empty());
    assert!(found.steps.iter().any(|s| matches!(s, Step::Restore { path, .. } if path.ends_with("dinput8.dll"))), "{:#?}", found.steps);

    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/dinput8.dll"), original, "the game's file is back");
    assert!(!g.has("Binaries/Win64/dinput8.dll.lopari-backup"));
    assert!(!g.has("Binaries/Win64/DemoHeadTracking.asi"));
    assert!(!g.has("Binaries/Win64/CameraUnlock.ini"));
    assert!(!g.has("Binaries/Win64/DemoHeadTracking.log"));
    assert!(g.has("Binaries/Win64/Demo.exe"));
    // Everything touched is kept, at its place in the game folder.
    assert_eq!(fs::read(join(&done.kept, "Binaries/Win64/dinput8.dll")).unwrap(), LOADER_HASH_OF);
    assert_eq!(fs::read(join(&done.kept, "Binaries/Win64/dinput8.dll.lopari-backup")).unwrap(), original);
    assert!(join(&done.kept, "Binaries/Win64/DemoHeadTracking.asi").is_file());
    let log = fs::read_to_string(&done.log).unwrap();
    assert!(log.contains("put back") && log.contains("dinput8.dll.lopari-backup"), "{log}");
    assert!(log.contains("removed") && log.contains("DemoHeadTracking.asi"), "{log}");
    assert!(log.trim_end().ends_with(&format!("done: {} files kept in {}", done.files, done.kept.display())), "{log}");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None, "nothing is left to find");
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn a_proxy_without_its_backup_whose_name_windows_has_is_removed() {
    let g = Game::new();
    let exe = demo_exe(&g);
    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("Binaries/Win64/dinput8.dll"));
    // The empty folder the exe sits in stays.
    assert!(g.has("Binaries/Win64/Demo.exe"));
}

#[test]
fn a_dll_that_is_not_ours_stays_and_leftovers_alone_are_not_reported() {
    let g = Game::new();
    let exe = demo_exe(&g);
    // Another author's dinput8 and our settings from a mod already removed.
    write(&g.root(), "Binaries/Win64/dinput8.dll", b"someone else's proxy");
    write(&g.root(), "Binaries/Win64/CameraUnlock.ini", b"[CameraUnlock]");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);

    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("dinput8.dll") && l.why.contains("not recognisably ours")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/dinput8.dll"), b"someone else's proxy");
    assert!(!g.has("Binaries/Win64/DemoHeadTracking.asi"));
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn the_asi_loader_stays_while_it_loads_another_mod() {
    let g = Game::new();
    let exe = demo_exe(&g);
    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    write(&g.root(), "Binaries/Win64/scripts/WidescreenFix.asi", b"another mod");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.why.contains("WidescreenFix.asi")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/dinput8.dll"), LOADER_HASH_OF);
    assert!(!g.has("Binaries/Win64/DemoHeadTracking.asi"));
    // The record that says the mod installed the loader stays with it.
    assert!(g.has("Binaries/Win64/.headtracking-state.json"));
}

#[test]
fn the_mod_s_own_shim_comes_out_beside_another_author_s_asi() {
    let g = Game::new();
    let exe = demo_exe(&g);
    let original = b"the game's own tobii".to_vec();
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll", b"shim with CameraUnlock inside");
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.lopari-backup", &original);
    write(&g.root(), "Binaries/Win64/WidescreenFix.asi", b"another author's mod");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the shim is the mod");
    assert!(found.left.is_empty(), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/tobii_gameintegration_x64.dll"), original, "the game's file is back");
    assert_eq!(g.read("Binaries/Win64/WidescreenFix.asi"), b"another author's mod");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None, "nothing is left to find");
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn an_asi_loader_that_stays_for_another_mod_is_not_taken_out_as_the_loader_lopari_installed() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    write(&g.root(), "Binaries/Win64/scripts/WidescreenFix.asi", b"another mod");
    let receipt = serde_json::json!({
        "receiptVersion": 1,
        "packageId": "demo",
        "gameId": "demo",
        "installPath": g.root().display().to_string(),
        "files": [
            { "path": "Binaries/Win64/dinput8.dll", "sha256": sha(LOADER_HASH_OF), "source": "loader" },
            { "path": "Binaries/Win64/DemoHeadTracking.asi", "sha256": sha(b"plugin"), "source": "package" }
        ],
        "backups": [],
        "loaderInstalledByUs": true
    });
    write(&g.receipts(), "demo/demo.json", receipt.to_string().as_bytes());
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("dinput8.dll") && l.why.contains("WidescreenFix.asi")), "{:#?}", found.left);
    assert!(!found.steps.iter().any(|s| s.path().ends_with("dinput8.dll")), "{:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/dinput8.dll"), LOADER_HASH_OF);
    assert!(!g.has("Binaries/Win64/DemoHeadTracking.asi"));
}

fn pond(g: &Game) -> PathBuf {
    write(&g.root(), "Pond.exe", &pe64());
    write(&g.root(), "BepInEx/core/BepInEx.dll", b"bepinex");
    write(&g.root(), "BepInEx/config/BepInEx.cfg", b"[Logging]");
    write(&g.root(), "BepInEx/LogOutput.log", b"log");
    write(&g.root(), "winhttp.dll", b"doorstop");
    write(&g.root(), "doorstop_config.ini", b"[General]");
    write(&g.root(), "changelog.txt", b"the game's own changelog");
    write(&g.root(), "bin/tool.dll", b"tool");
    write(&g.root(), "bin/game.dll", b"the game's own");
    write(&g.root(), "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll", b"has CameraUnlock in it");
    write(&g.root(), "BepInEx/plugins/PondHeadTracking/PondHeadTracking.pdb", b"symbols");
    write(&g.root(), "BepInEx/config/CameraUnlock.ini", b"[CameraUnlock]");
    g.root().join("Pond.exe")
}

#[test]
fn a_loader_the_mod_did_not_install_is_left_alone() {
    let g = Game::new();
    let exe = pond(&g);
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.why.contains("BepInEx5 loader stays") && l.why.contains("no .headtracking-state.json")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll"));
    assert!(!g.has("BepInEx/config/CameraUnlock.ini"));
    for f in ["BepInEx/core/BepInEx.dll", "BepInEx/config/BepInEx.cfg", "winhttp.dll", "doorstop_config.ini"] {
        assert!(g.has(f), "{f} stays");
    }
}

#[test]
fn a_loader_the_state_file_says_the_mod_installed_comes_out_file_by_file_unless_it_loads_something_else() {
    let g = Game::new();
    let exe = pond(&g);
    write(&g.root(), ".headtracking-state.json", "\u{feff}{\"framework\":{\"type\":\"BepInEx\",\"installed_by_us\":true}}".as_bytes());
    write(&g.root(), "BepInEx/plugins/Other/Other.dll", b"another mod");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.why.contains("it also loads BepInEx/plugins/Other/Other.dll")), "{:#?}", found.left);

    fs::remove_dir_all(join(&g.root(), "BepInEx/plugins/Other")).unwrap();
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    for f in ["BepInEx/core", "winhttp.dll", "doorstop_config.ini", "bin/tool.dll", ".headtracking-state.json", "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll"] {
        assert!(!g.has(f), "{f} is gone");
    }
    // Only files byte for byte what the loader installed come out: what it or the player
    // wrote since stays, and so does a game file the loader's archive shares a name with.
    for f in ["Pond.exe", "bin/game.dll", "changelog.txt", "BepInEx/config/BepInEx.cfg", "BepInEx/LogOutput.log"] {
        assert!(g.has(f), "{f} stays");
    }
    assert!(found.left.iter().any(|l| l.path.ends_with("changelog.txt") && l.why.contains("changed since")), "{:#?}", found.left);
    assert!(join(&done.kept, "BepInEx/core/BepInEx.dll").is_file());
    assert!(join(&done.kept, ".headtracking-state.json").is_file());
}

#[test]
fn lopari_s_receipt_names_files_and_is_moved_out() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    write(&g.root(), "Binaries/Win64/Extra.dll", b"a build only the receipt knows");
    let receipt = serde_json::json!({
        "receiptVersion": 1,
        "packageId": "demo",
        "gameId": "demo",
        "installPath": g.root().display().to_string().to_uppercase(),
        "files": [
            { "path": "Binaries/Win64/Extra.dll", "sha256": sha(b"a build only the receipt knows"), "source": "package" }
        ],
        "backups": [],
        "loaderInstalledByUs": false
    });
    write(&g.receipts(), "demo/demo.json", receipt.to_string().as_bytes());
    // Another package's receipt is not read, even one that does not parse.
    write(&g.receipts(), "other/other.json", b"not json");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("Binaries/Win64/Extra.dll"));
    assert!(!g.receipts().join("demo/demo.json").exists());
    assert!(g.receipts().join("other/other.json").exists());
    assert!(done.kept.join("lopari-receipts/demo/demo.json").is_file());
}

#[test]
fn a_mod_found_by_its_build_s_hash_comes_out() {
    let g = Game::new();
    let exe = pond(&g);
    write(&g.root(), "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll", b"pond build");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.steps.iter().any(|s| matches!(s, Step::Remove { why, .. } if why.contains("pond-headtracking/release"))), "{:#?}", found.steps);
}

#[test]
fn lopari_s_loader_files_stay_beside_another_mod_and_come_out_alone() {
    let g = Game::new();
    write(&g.root(), "Pond.exe", &pe64());
    write(&g.root(), "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll", b"pond build");
    write(&g.root(), "MelonLoader/MelonLoader.dll", b"melon");
    write(&g.root(), "Mods/Other.dll", b"another author's mod");
    let receipt = serde_json::json!({
        "packageId": "pond",
        "installPath": g.root().display().to_string(),
        "files": [
            { "path": "BepInEx/plugins/PondHeadTracking/PondHeadTracking.dll", "sha256": sha(b"pond build"), "source": "package" },
            { "path": "MelonLoader/MelonLoader.dll", "sha256": sha(b"melon"), "source": "loader" }
        ],
        "backups": [],
        "loaderInstalledByUs": true
    });
    write(&g.receipts(), "pond/pond.json", receipt.to_string().as_bytes());
    let exe = g.root().join("Pond.exe");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("MelonLoader.dll") && l.why.contains("Mods/Other.dll")), "{:#?}", found.left);

    fs::remove_file(join(&g.root(), "Mods/Other.dll")).unwrap();
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("MelonLoader"));
    assert!(!g.receipts().join("pond/pond.json").exists());
}

#[test]
fn a_settings_file_lopari_backed_up_comes_back_and_a_missing_backup_leaves_the_file() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    write(&g.root(), "Binaries/Win64/Engine.ini", b"the mod's settings for the engine");
    write(&g.root(), "Binaries/Win64/Engine.ini.lopari-backup", b"the game's settings");
    write(&g.root(), "Binaries/Win64/Input.ini", b"the mod's input");
    let receipt = serde_json::json!({
        "packageId": "demo",
        "installPath": g.root().display().to_string(),
        "files": [
            { "path": "Binaries/Win64/Engine.ini", "sha256": sha(b"the mod's settings for the engine"), "source": "package" },
            { "path": "Binaries/Win64/Input.ini", "sha256": sha(b"the mod's input"), "source": "package" }
        ],
        "backups": [
            { "path": "Binaries/Win64/Engine.ini", "backupPath": "Binaries/Win64/Engine.ini.lopari-backup" },
            { "path": "Binaries/Win64/Input.ini", "backupPath": "Binaries/Win64/Input.ini.lopari-backup" }
        ],
        "loaderInstalledByUs": false
    });
    write(&g.receipts(), "demo/demo.json", receipt.to_string().as_bytes());
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("Input.ini") && l.why.contains("which is gone")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/Engine.ini"), b"the game's settings");
    assert_eq!(g.read("Binaries/Win64/Input.ini"), b"the mod's input");
}

#[test]
fn a_mod_headstart_cannot_undo_is_named_and_left_whole() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let mut found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    found.unsupported.push("Demo Head Tracking is installed through MonoCecil".into());
    let e = uninstall(&found, &g.keep(), SystemTime::now()).unwrap_err().to_string();
    assert!(e.contains("MonoCecil"), "{e}");
    assert!(g.has("Binaries/Win64/DemoHeadTracking.asi"));
    assert!(!g.keep().exists());
}

#[test]
fn two_removals_keep_their_files_apart() {
    let g = Game::new();
    let exe = demo_exe(&g);
    let now = SystemTime::now();
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"first");
    let a = uninstall(&find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap(), &g.keep(), now).unwrap();
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"second");
    let b = uninstall(&find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap(), &g.keep(), now).unwrap();
    assert_ne!(a.kept, b.kept);
    assert_eq!(fs::read(join(&a.kept, "Binaries/Win64/DemoHeadTracking.asi")).unwrap(), b"first");
    assert_eq!(fs::read(join(&b.kept, "Binaries/Win64/DemoHeadTracking.asi")).unwrap(), b"second");
}

#[cfg(windows)]
#[test]
fn a_junction_in_a_loader_s_mod_folder_is_refused() {
    let g = Game::new();
    let exe = pond(&g);
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"BepInEx","installed_by_us":true}}"#);
    let elsewhere = g.dir.path().join("elsewhere");
    fs::create_dir_all(&elsewhere).unwrap();
    let link = join(&g.root(), "BepInEx/plugins/Linked");
    let ok = std::process::Command::new("cmd")
        .args(["/c", "mklink", "/J"])
        .arg(&link)
        .arg(&elsewhere)
        .output()
        .unwrap()
        .status
        .success();
    assert!(ok, "mklink /J");
    let e = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap_err().to_string();
    assert!(e.contains("link"), "{e}");

    // With the mod's own plugin gone there is no mod, and another mod's link is no reason to refuse the game.
    fs::remove_dir_all(join(&g.root(), "BepInEx/plugins/PondHeadTracking")).unwrap();
    fs::remove_file(join(&g.root(), "BepInEx/config/CameraUnlock.ini")).unwrap();
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);
}

#[test]
fn an_asi_loader_nothing_says_the_mod_installed_stays() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("dinput8.dll") && l.why.contains("may be the player's")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/dinput8.dll"), LOADER_HASH_OF);
}

#[test]
fn a_legacy_receipt_is_no_evidence_but_is_moved_out() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    // A verify put the game's own DLL back where the receipt's hash was taken from it.
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll", b"the game's tobii");
    let receipt = serde_json::json!({
        "packageId": "demo",
        "installPath": g.root().display().to_string(),
        "legacyImported": true,
        "files": [{ "path": "Binaries/Win64/tobii_gameintegration_x64.dll", "sha256": sha(b"the game's tobii"), "source": "package" }],
        "backups": [],
        "loaderInstalledByUs": true
    });
    write(&g.receipts(), "demo/demo.json", receipt.to_string().as_bytes());
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/tobii_gameintegration_x64.dll"), b"the game's tobii");
    assert!(!g.receipts().join("demo/demo.json").exists());
}

#[test]
fn the_original_comes_back_from_whichever_backup_is_not_a_copy_of_the_mod() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll", b"shim, CameraUnlock v2");
    // The script install moved the game's DLL to .backup; Lopari later moved the older shim aside.
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.lopari-backup", b"shim, CameraUnlock v1");
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.backup", b"the game's tobii");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/tobii_gameintegration_x64.dll"), b"the game's tobii");
    assert!(!g.has("Binaries/Win64/tobii_gameintegration_x64.dll.lopari-backup"));
    assert!(!g.has("Binaries/Win64/tobii_gameintegration_x64.dll.backup"));
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn a_backup_that_is_the_mod_s_own_file_is_never_put_back() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll", b"shim, CameraUnlock");
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.backup", b"shim, CameraUnlock");
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64_real.dll", b"the shim's forward target, CameraUnlock");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("a shim that stays still loads");
    // The game's own DLL is nowhere to put back, so the shim stays rather than leave a hole, the
    // DLL it forwards to stays with it, and it still counts as loaded.
    assert!(found.loads.contains(&"Binaries/Win64/tobii_gameintegration_x64.dll".to_string()), "{:#?}", found.loads);
    assert!(found.left.iter().any(|l| l.path.ends_with("tobii_gameintegration_x64_real.dll") && l.why.contains("forwards to it")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.has("Binaries/Win64/tobii_gameintegration_x64.dll"));
    assert!(g.has("Binaries/Win64/tobii_gameintegration_x64.dll.backup"));
    assert!(g.has("Binaries/Win64/tobii_gameintegration_x64_real.dll"));
}

#[test]
fn a_mod_file_already_gone_has_its_original_put_back() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.backup", b"the game's tobii");
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    // Without a record of the install, a .backup may be another tool's: it is not put back.
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(!found.steps.iter().any(|s| matches!(s, Step::Restore { .. })), "{:#?}", found.steps);
    fs::remove_file(join(&g.root(), "Binaries/Win64/DemoHeadTracking.asi")).unwrap();
    asi_state(&g);
    // A stranded original is not the mod: with nothing of the mod's own left, nothing is offered.
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the mod's plugin is there");
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/tobii_gameintegration_x64.dll"), b"the game's tobii");
    assert!(!g.has("Binaries/Win64/tobii_gameintegration_x64.dll.backup"));
}

#[test]
fn a_proxy_already_gone_has_its_original_put_back_beside_another_author_s_asi() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll.backup", b"the game's tobii");
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    write(&g.root(), "Binaries/Win64/scripts/WidescreenFix.asi", b"another mod");
    asi_state(&g);
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the mod's plugin is there");
    assert!(!found.left.iter().any(|l| l.why.contains("the ASI loader stays")), "no loader is there to stay: {:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Binaries/Win64/tobii_gameintegration_x64.dll"), b"the game's tobii");
    assert!(!g.has("Binaries/Win64/tobii_gameintegration_x64.dll.backup"));
    assert_eq!(g.read("Binaries/Win64/scripts/WidescreenFix.asi"), b"another mod");
}

#[test]
fn a_state_file_for_another_framework_does_not_free_the_loader() {
    let g = Game::new();
    let exe = pond(&g);
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"MonoCecil","installed_by_us":true}}"#);
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.left.iter().any(|l| l.why.contains("BepInEx5 loader stays: no")), "{:#?}", found.left);
}

#[test]
fn folders_the_mod_emptied_are_tidied_up_to_the_game_folder() {
    let g = Game::new();
    let exe = pond(&g);
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"BepInEx","installed_by_us":true}}"#);
    fs::remove_file(join(&g.root(), "BepInEx/plugins/PondHeadTracking/PondHeadTracking.pdb")).unwrap();
    write(&g.root(), "BepInEx/plugins/PondHeadTracking.dll", b"legacy CameraUnlock build");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("BepInEx/plugins"));
    assert!(!g.has("BepInEx/core"));
    assert!(g.has("BepInEx/config/BepInEx.cfg"));
}

#[cfg(windows)]
#[test]
fn nothing_is_touched_through_a_junction_part_way_down_a_path() {
    let g = Game::new();
    let elsewhere = g.dir.path().join("elsewhere");
    write(&elsewhere, "Win64/Demo.exe", &pe64());
    write(&elsewhere, "Win64/DemoHeadTracking.asi", b"plugin");
    fs::create_dir_all(g.root()).unwrap();
    let ok = std::process::Command::new("cmd")
        .args(["/c", "mklink", "/J"])
        .arg(g.root().join("Binaries"))
        .arg(&elsewhere)
        .output()
        .unwrap()
        .status
        .success();
    assert!(ok, "mklink /J");
    let exe = join(&g.root(), "Binaries/Win64/Demo.exe");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    let e = uninstall(&found, &g.keep(), SystemTime::now()).unwrap_err().to_string();
    assert!(e.contains("link"), "{e}");
    assert!(elsewhere.join("Win64/DemoHeadTracking.asi").is_file());
    assert!(!g.keep().exists());
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn a_dll_the_game_finds_in_windows_comes_out_without_a_backup_and_one_it_does_not_stays() {
    let g = Game::new();
    let exe = demo_exe(&g);
    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/tobii_gameintegration_x64.dll", b"shim, CameraUnlock");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().unwrap();
    assert!(found.steps.iter().any(|s| matches!(s, Step::Remove { path, why } if path.ends_with("dinput8.dll") && why.contains("System32"))), "{:#?}", found.steps);
    assert!(found.left.iter().any(|l| l.path.ends_with("tobii_gameintegration_x64.dll")), "{:#?}", found.left);
}

#[test]
fn a_lua_mod_is_found_by_its_scripts_and_named_but_not_taken_out() {
    let g = Game::new();
    write(&g.root(), "Lua/Binaries/Win64/Lua-Win64-Shipping.exe", &pe64());
    let exe = join(&g.root(), "Lua/Binaries/Win64/Lua-Win64-Shipping.exe");
    // A config the player tuned is not the released one, and alone it is nothing to offer.
    write(&g.root(), "Lua/Binaries/Win64/Mods/HeadTracking/config.json", b"{ \"tuned\": true }");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);
    write(&g.root(), "Lua/Binaries/Win64/Mods/HeadTracking/Scripts/main.lua", b"-- main.lua");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the released script is the mod's");
    assert_eq!(found.names, vec!["Lua Head Tracking"]);
    assert_eq!(found.unsupported, vec!["Lua Head Tracking is installed through UE4SS"]);
    let e = uninstall(&found, &g.keep(), SystemTime::now()).unwrap_err().to_string();
    assert!(e.contains("UE4SS"), "{e}");
    assert!(g.has("Lua/Binaries/Win64/Mods/HeadTracking/Scripts/main.lua"));
}

#[test]
fn settings_and_a_loader_the_mod_left_are_not_the_mod() {
    let t = serde_json::json!({"schema":2,"mods":[{"repo":"cet-headtracking","name":"CET Head Tracking","game":"CET","exe":"bin/x64/Cet.exe","strategy":"CET",
        "files":[
            {"path":"bin/x64/plugins/cyber_engine_tweaks/mods/HeadTracking/CameraUnlock.ini","role":"config"},
            {"path":"red4ext/plugins/HeadTrackingAim.dll","role":"plugin"}],
        "loaders":[{"kind":"CET","detect":["bin/x64/plugins/cyber_engine_tweaks.asi"],
            "files":[{"path":"bin/x64/plugins/cyber_engine_tweaks.asi","sha256":sha(b"cet")}]}],
        "unsupported":["an uninstall.cmd of its own"]}],"builds":{},"vendored":{}});
    let table = parse(&t.to_string()).unwrap();
    let g = Game::new();
    write(&g.root(), "bin/x64/Cet.exe", &pe64());
    let exe = join(&g.root(), "bin/x64/Cet.exe");
    write(&g.root(), ".headtracking-state.json", "\u{feff}{\"framework\":{\"type\":\"CET\",\"installed_by_us\":true}}".as_bytes());
    write(&g.root(), "bin/x64/plugins/cyber_engine_tweaks.asi", b"cet");
    write(&g.root(), "bin/x64/plugins/cyber_engine_tweaks/mods/HeadTracking/CameraUnlock.ini", b"[CameraUnlock]");
    assert_eq!(find_in(&table, &exe, &g.receipts(), &g.places()).unwrap(), None, "the settings its uninstall keeps and the loader are not the mod");
    write(&g.root(), "red4ext/plugins/HeadTrackingAim.dll", b"plugin with CameraUnlock inside");
    let found = find_in(&table, &exe, &g.receipts(), &g.places()).unwrap().expect("the mod's plugin is there");
    assert_eq!(found.loads, vec!["red4ext/plugins/HeadTrackingAim.dll"]);
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn an_asi_loader_the_mod_installed_is_not_the_mod_once_its_plugin_is_gone() {
    let g = Game::new();
    let exe = demo_exe(&g);
    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/CameraUnlock.ini", b"[CameraUnlock]");
    // The table lists logs and .pdb files as the mod's plugin, but they never run.
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.pdb", b"symbols");
    write(&g.root(), "Binaries/Win64/HeadTracking.log", b"log");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn an_asi_loader_lopari_recorded_as_the_package_is_not_the_mod() {
    let g = Game::new();
    let exe = demo_exe(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    write(&g.root(), "Binaries/Win64/WidescreenFix.asi", b"another author's mod");
    let receipt = serde_json::json!({
        "receiptVersion": 1,
        "packageId": "demo",
        "gameId": "demo",
        "installPath": g.root().display().to_string(),
        "files": [
            { "path": "Binaries/Win64/dinput8.dll", "sha256": sha(LOADER_HASH_OF), "source": "package" },
            { "path": "Binaries/Win64/DemoHeadTracking.asi", "sha256": sha(b"plugin"), "source": "package" }
        ],
        "backups": [],
        "loaderInstalledByUs": false
    });
    write(&g.receipts(), "demo/demo.json", receipt.to_string().as_bytes());
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None);
    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the mod's plugin is there");
    assert!(found.left.iter().any(|l| l.path.ends_with("dinput8.dll") && l.why.contains("WidescreenFix.asi")), "{:#?}", found.left);
}

#[cfg(windows)]
#[test]
fn an_executable_matches_a_mod_by_its_path_from_the_install_folder() {
    assert_eq!(root_for(Path::new(r"C:\G\Binaries\Win64\Demo.exe"), "Binaries/Win64/demo.EXE"), Some(PathBuf::from(r"C:\G")));
    assert_eq!(root_for(Path::new(r"C:\G\Other\Win64\Demo.exe"), "Binaries/Win64/Demo.exe"), None);
    assert_eq!(root_for(Path::new(r"C:\G\Demo.exe"), "Binaries/Win64/Demo.exe"), None);
}

#[test]
fn the_table_refuses_paths_that_leave_the_game_folder() {
    let bad = |path: &str| {
        let t = serde_json::json!({"schema":2,"mods":[{"repo":"x-headtracking","name":"X","game":"X","exe":"X.exe","strategy":null,
            "files":[{"path":path,"role":"plugin"}],"loaders":[],"unsupported":[]}],"builds":{},"vendored":{}});
        parse(&t.to_string()).is_err()
    };
    assert!(bad("../evil.dll"));
    assert!(bad("C:/Windows/evil.dll"));
    assert!(bad("a\\b.dll"));
    assert!(!bad("a/b.dll"));
}

#[test]
fn timestamps_are_utc_dates() {
    assert_eq!(timestamp(UNIX_EPOCH + std::time::Duration::from_secs(1_793_872_800)), "2026-11-05T10:00:00Z");
}

#[test]
fn every_process_is_looked_at_for_the_folder_it_runs_from() {
    let here = std::env::current_exe().unwrap();
    // This test process is left out, and nothing runs from a folder that is not there.
    assert!(crate::process::running_in(here.parent().unwrap()).unwrap().iter().all(|(pid, _)| *pid != std::process::id()));
    assert!(crate::process::running_in(Path::new(r"C:\no such folder for headstart")).unwrap().is_empty());
}

/// A Microsoft Store game's executable cannot be opened (access is denied). Headstart reads it only
/// to learn where Windows keeps a DLL the mod replaced, so a game without that question is
/// checked without it, and a game with it fails naming the executable.
#[test]
fn an_executable_that_cannot_be_read_is_needed_only_to_put_a_windows_dll_back() {
    let g = Game::new();
    fs::create_dir_all(g.root().join("Binaries/Win64")).unwrap();
    let exe = join(&g.root(), "Binaries/Win64/Demo.exe");
    assert_eq!(find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap(), None, "nothing of the mod's: clean");

    write(&g.root(), "Binaries/Win64/DemoHeadTracking.asi", b"plugin");
    let found = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap().expect("the plugin is found");
    assert!(found.loads.iter().any(|l| l.ends_with("DemoHeadTracking.asi")), "{:#?}", found.loads);

    asi_state(&g);
    write(&g.root(), "Binaries/Win64/dinput8.dll", LOADER_HASH_OF);
    let e = find_in(&fixture_table(), &exe, &g.receipts(), &g.places()).unwrap_err().to_string();
    assert!(e.contains("opening") && e.contains("Demo.exe"), "{e}");
}

/// Outer Wilds, with OWMM's default OWML holding our mod and another author's beside it.
struct Wilds {
    g: Game,
    exe: PathBuf,
}

const WILDS_ID: &str = "itsloopyo.OuterWildsHeadTracking";

impl Wilds {
    fn new() -> Self {
        let g = Game::new();
        write(&g.root(), "OuterWilds.exe", &pe64());
        let exe = join(&g.root(), "OuterWilds.exe");
        let w = Wilds { g, exe };
        w.put_mod(&w.owml(), WILDS_ID);
        write(&w.mods(), "udkyo.Sprint/manifest.json", br#"{"uniqueName":"udkyo.Sprint","filename":"SprintMod.dll"}"#);
        write(&w.mods(), "udkyo.Sprint/SprintMod.dll", b"another author's mod");
        write(&w.mods(), "udkyo.Sprint/config.json", br#"{"enabled":true}"#);
        w
    }
    fn owml(&self) -> PathBuf {
        self.g.roaming().join("OuterWildsModManager").join("OWML")
    }
    fn mods(&self) -> PathBuf {
        self.owml().join("Mods")
    }
    /// Our mod as OWMM installs it into `owml`, in the folder `folder` under Mods.
    fn put_mod(&self, owml: &Path, folder: &str) {
        let d = join(&owml.join("Mods"), folder);
        write(&d, "OuterWildsHeadTracking.dll", b"MZ ... CameraUnlock.Core ...");
        write(&d, "CameraUnlock.Core.dll", b"MZ ... CameraUnlock ...");
        write(&d, "manifest.json", format!(r#"{{"filename":"OuterWildsHeadTracking.dll","uniqueName":"{WILDS_ID}"}}"#).as_bytes());
        write(&d, "default-config.json", br#"{"enabled":true,"settings":{}}"#);
        write(&d, "config.json", br#"{"enabled":true,"settings":{}}"#);
    }
    fn find(&self) -> Option<super::Found> {
        find_in(table(), &self.exe, &self.g.receipts(), &self.g.places()).unwrap()
    }
}

#[test]
fn the_outer_wilds_mod_comes_out_of_owml_s_mods_folder_and_another_author_s_mod_stays() {
    let w = Wilds::new();
    let receipt = serde_json::json!({
        "receiptVersion": 1,
        "packageId": "outer-wilds",
        "gameId": "outer-wilds",
        "installPath": w.g.root().display().to_string(),
        "modHome": w.mods().join(WILDS_ID).display().to_string(),
        "files": [{ "path": "OuterWildsHeadTracking.dll", "sha256": sha(b"x"), "source": "package", "base": "mod_home" }],
        "backups": [],
        "patches": [],
        "loaderInstalledByUs": false
    });
    write(&w.g.receipts(), "outer-wilds/outer-wilds.json", receipt.to_string().as_bytes());
    write(&w.mods().join(WILDS_ID), ".headtracking-state.json", br#"{"framework":{"type":"OWML"}}"#);
    // Another author's manifest Headstart cannot read is not ours, and stops nothing.
    write(&w.mods(), "someone.Else/manifest.json", &[0xff, 0xfe, b'{', 0]);

    let found = w.find().expect("the mod is found in OWML's Mods folder");
    assert_eq!(found.repos, ["outer-wilds-headtracking"]);
    assert_eq!(found.root, w.mods());
    assert_eq!(found.place.to_string(), "OWML's Mods folder");
    assert_eq!(found.loads, [format!("{WILDS_ID}/CameraUnlock.Core.dll"), format!("{WILDS_ID}/OuterWildsHeadTracking.dll")]);
    assert!(found.unsupported.is_empty() && found.left.is_empty(), "{found:#?}");

    let done = uninstall(&found, &w.g.keep(), SystemTime::now()).unwrap();
    assert_eq!(done.files, 7, "six files and Lopari's receipt");
    assert!(!w.mods().join(WILDS_ID).exists(), "the mod's folder goes once it is empty, as OWMM's uninstall leaves it");
    assert!(w.mods().join("udkyo.Sprint/SprintMod.dll").is_file());
    assert!(!w.g.receipts().join("outer-wilds/outer-wilds.json").exists());
    assert!(join(&done.kept, &format!("{WILDS_ID}/config.json")).is_file(), "the player's settings are kept");
    assert!(done.kept.join("lopari-receipts/outer-wilds/outer-wilds.json").is_file());
    assert_eq!(w.find(), None, "nothing is left to find");
}

#[test]
fn the_outer_wilds_mod_is_found_wherever_owmm_keeps_owml_and_in_a_folder_of_any_name() {
    let w = Wilds::new();
    fs::remove_dir_all(w.mods().join(WILDS_ID)).unwrap();
    let elsewhere = w.g.dir.path().join("D").join("OWML");
    w.put_mod(&elsewhere, "HeadTracking-manual/inner");
    assert_eq!(w.find(), None, "OWMM's default OWML holds only the other author's mod");
    let settings = serde_json::json!({ "owmlPath": elsewhere.display().to_string() });
    write(&w.g.roaming(), "ow-mods/ow-mod-man/data/settings.json", settings.to_string().as_bytes());
    let found = w.find().expect("found in the OWML OWMM's settings name");
    assert_eq!(found.root, elsewhere.join("Mods"));
    assert_eq!(found.loads, ["HeadTracking-manual/inner/CameraUnlock.Core.dll", "HeadTracking-manual/inner/OuterWildsHeadTracking.dll"]);
    // A copy inside the mod's own folder is taken out with it, once.
    w.put_mod(&elsewhere, "HeadTracking-manual/inner/copy");
    assert_eq!(w.find().unwrap().loads.len(), 4);
    write(&w.g.roaming(), "ow-mods/ow-mod-man/data/settings.json", br#"{"owmlPath":""}"#);
    find_in(table(), &w.exe, &w.g.receipts(), &w.g.places()).unwrap_err();
}

#[test]
fn a_disabled_outer_wilds_mod_does_not_load_and_is_not_reported() {
    let w = Wilds::new();
    let d = w.mods().join(WILDS_ID);
    write(&d, "config.json", br#"{"enabled":false,"settings":{}}"#);
    assert_eq!(w.find(), None);
    // Without a config.json OWML goes by default-config.json.
    fs::remove_file(d.join("config.json")).unwrap();
    assert!(w.find().is_some());
    write(&d, "default-config.json", br#"{"enabled":false}"#);
    assert_eq!(w.find(), None);
    write(&d, "config.json", b"not json");
    find_in(table(), &w.exe, &w.g.receipts(), &w.g.places()).unwrap_err();
}

#[test]
fn owml_set_up_for_another_copy_of_outer_wilds_does_not_load_into_this_one() {
    let w = Wilds::new();
    let other = w.g.dir.path().join("Epic").join("OuterWilds");
    fs::create_dir_all(&other).unwrap();
    write(&w.owml(), "OWML.Config.json", serde_json::json!({ "gamePath": other.display().to_string() }).to_string().as_bytes());
    assert_eq!(w.find(), None);
    // A gamePath that leads nowhere starts no other copy, so the mod still counts here.
    write(&w.owml(), "OWML.Config.json", br#"{"gamePath":"Q:/Gone/Outer Wilds"}"#);
    assert!(w.find().is_some());
    let this = serde_json::json!({ "gamePath": w.g.root().display().to_string().replace('\\', "/").to_uppercase() + "/" });
    write(&w.owml(), "OWML.Config.json", this.to_string().as_bytes());
    assert!(w.find().is_some(), "the same folder, written as OWML writes it");
}

#[test]
fn a_file_in_the_outer_wilds_mod_s_folder_that_is_not_ours_stays_with_the_folder() {
    let w = Wilds::new();
    let d = w.mods().join(WILDS_ID);
    write(&d, "notes.txt", b"the player's");
    write(&d, "0Harmony.dll", b"someone else's library");
    let found = w.find().unwrap();
    let mut left: Vec<String> = found.left.iter().map(|l| l.path.file_name().unwrap().to_string_lossy().into_owned()).collect();
    left.sort();
    assert_eq!(left, ["0Harmony.dll", "notes.txt"]);
    uninstall(&found, &w.g.keep(), SystemTime::now()).unwrap();
    assert!(d.join("notes.txt").is_file() && d.join("0Harmony.dll").is_file());
    assert!(!d.join("manifest.json").exists() && !d.join("OuterWildsHeadTracking.dll").exists());
}

#[test]
fn the_table_holds_an_owml_mod_to_its_manifest_alone() {
    let base = |m: serde_json::Value| serde_json::json!({ "schema": 2, "mods": [m], "builds": {}, "vendored": {} }).to_string();
    let m = serde_json::json!({ "repo": "w-headtracking", "name": "W", "game": "W", "exe": "W.exe", "strategy": "OWML", "files": [], "loaders": [], "unsupported": [], "owml": { "unique_name": "a.W" } });
    parse(&base(m.clone())).unwrap();
    let mut with_file = m.clone();
    with_file["files"] = serde_json::json!([{ "path": "W.dll", "role": "plugin" }]);
    parse(&base(with_file)).unwrap_err();
    let mut no_name = m.clone();
    no_name["owml"]["unique_name"] = "".into();
    parse(&base(no_name)).unwrap_err();
    let mut beside = m.clone();
    beside["repo"] = "v-headtracking".into();
    beside["owml"] = serde_json::Value::Null;
    beside["files"] = serde_json::json!([{ "path": "V.dll", "role": "plugin" }]);
    let two = serde_json::json!({ "schema": 2, "mods": [m, beside], "builds": {}, "vendored": {} }).to_string();
    parse(&two).unwrap_err();
}
