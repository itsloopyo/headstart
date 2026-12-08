// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Mods whose uninstall does more than delete the files it put in: a patched game assembly, a
//! game DLL moved to another name, a site JVM config, a line in a file other mods share, files
//! in BeamNG's user folder, and the shims with an uninstall of their own.

use std::fs;
#[cfg(windows)]
use std::path::PathBuf;
use std::time::SystemTime;

use super::disk::join;
use super::plan::{find_in, Found, Step};
use super::table::{parse, table, Edit, Table};
use super::tests::{pe64, sha, write, Game, LOADER_HASH_OF};
use super::uninstall::uninstall;

fn one_mod(m: serde_json::Value) -> Table {
    let t = serde_json::json!({ "schema": 2, "mods": [m], "builds": {}, "vendored": { sha(LOADER_HASH_OF): "x-headtracking/vendor/ultimate-asi-loader/bink2w64.dll" } });
    parse(&t.to_string()).unwrap()
}

fn find(t: &Table, g: &Game, exe: &str) -> Option<Found> {
    write(&g.root(), exe, &pe64());
    find_in(t, &join(&g.root(), exe), &g.receipts(), &g.places()).unwrap()
}

fn index_of(found: &Found, name: &str) -> usize {
    found.steps.iter().position(|s| s.path().ends_with(name)).unwrap_or_else(|| panic!("no step for {name}: {:#?}", found.steps))
}

const ASM: &str = "Paint_Data/Managed/Assembly-CSharp.dll";

/// A Cecil mod shaped as the generator writes the Painscreek one.
fn cecil() -> Table {
    one_mod(serde_json::json!({
        "repo": "paint-headtracking", "name": "Paint Head Tracking", "game": "Paint", "exe": "Paint.exe", "strategy": "MonoCecil",
        "files": [
            { "path": "Paint_Data/Managed/CameraUnlock.Core.dll", "role": "plugin" },
            { "path": "Paint_Data/Managed/HeadTracking.log", "role": "leftover" },
            { "path": "Paint_Data/Managed/PaintHeadTracking.dll", "role": "plugin" }
        ],
        "loaders": [], "unsupported": [],
        "patches": [{
            "target": ASM,
            "markers": ["HeadTracking_FastBoot", "HeadTracking_Patched_Paint"],
            "backups": [format!("{ASM}.original"), format!("{ASM}.lopari-backup"), format!("{ASM}.fastboot-backup")]
        }]
    }))
}

fn cecil_mod_files(g: &Game) {
    write(&g.root(), "Paint_Data/Managed/PaintHeadTracking.dll", b"the mod, CameraUnlock");
    write(&g.root(), "Paint_Data/Managed/CameraUnlock.Core.dll", b"core");
    write(&g.root(), "Paint_Data/Managed/HeadTracking.log", b"log");
}

fn utf16(s: &str) -> Vec<u8> {
    s.encode_utf16().flat_map(u16::to_le_bytes).collect()
}

#[test]
fn a_patched_assembly_comes_back_from_its_clean_copy_before_the_mod_s_files_go() {
    let g = Game::new();
    cecil_mod_files(&g);
    write(&g.root(), ASM, b"game code + HeadTracking_Patched_Paint_v2 type");
    write(&g.root(), &format!("{ASM}.original"), b"the game's own code");
    let found = find(&cecil(), &g, "Paint.exe").expect("the mod is found");
    assert!(found.unsupported.is_empty() && found.blocked.is_empty(), "{found:#?}");
    assert!(found.loads.contains(&ASM.to_string()), "{:?}", found.loads);
    assert!(matches!(&found.steps[0], Step::Restore { path, backup, why } if path.ends_with("Assembly-CSharp.dll") && backup.ends_with("Assembly-CSharp.dll.original") && why.contains("HeadTracking_Patched_Paint")), "{:#?}", found.steps);
    assert!(index_of(&found, "Assembly-CSharp.dll") < index_of(&found, "PaintHeadTracking.dll"));

    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(ASM), b"the game's own code");
    assert!(!g.has(&format!("{ASM}.original")));
    assert!(!g.has("Paint_Data/Managed/PaintHeadTracking.dll") && !g.has("Paint_Data/Managed/CameraUnlock.Core.dll"));
    assert_eq!(fs::read(join(&done.kept, ASM)).unwrap(), b"game code + HeadTracking_Patched_Paint_v2 type");
    assert_eq!(fs::read(join(&done.kept, &format!("{ASM}.original"))).unwrap(), b"the game's own code");
    assert_eq!(find_in(&cecil(), &join(&g.root(), "Paint.exe"), &g.receipts(), &g.places()).unwrap(), None);
}

/// The owner's Painscreek on 2026-12-03: the game's assembly had been replaced by a newer clean
/// one, and the .original beside it was an older build.
#[test]
fn a_clean_assembly_is_left_and_the_older_copy_beside_it_comes_out() {
    let g = Game::new();
    cecil_mod_files(&g);
    write(&g.root(), ASM, b"the game's current code");
    write(&g.root(), &format!("{ASM}.original"), b"the game's older code");
    let found = find(&cecil(), &g, "Paint.exe").expect("the mod's files are there");
    assert!(found.blocked.is_empty(), "{:?}", found.blocked);
    assert!(!found.steps.iter().any(|s| matches!(s, Step::Restore { .. })), "{:#?}", found.steps);
    assert!(found.steps.iter().any(|s| matches!(s, Step::Remove { path, why } if path.ends_with("Assembly-CSharp.dll.original") && why.contains("not put back"))), "{:#?}", found.steps);

    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(ASM), b"the game's current code");
    assert!(!g.has(&format!("{ASM}.original")));
    assert_eq!(fs::read(join(&done.kept, &format!("{ASM}.original"))).unwrap(), b"the game's older code");
    assert!(!join(&done.kept, ASM).exists(), "the game's assembly is not touched");
    assert!(!g.has("Paint_Data/Managed/PaintHeadTracking.dll"));
}

#[test]
fn a_patched_assembly_with_no_clean_copy_stops_the_removal_and_says_to_verify_the_game() {
    let g = Game::new();
    cecil_mod_files(&g);
    write(&g.root(), ASM, b"code HeadTracking_Patched_Paint_v2");
    let mut fast = b"code ".to_vec();
    fast.extend(utf16("HeadTracking_FastBoot_v2"));
    write(&g.root(), &format!("{ASM}.original"), &fast);
    let found = find(&cecil(), &g, "Paint.exe").expect("the mod is found");
    assert_eq!(found.blocked.len(), 1, "{found:#?}");
    assert!(found.blocked[0].to_string().contains("Verify integrity of game files"), "{}", found.blocked[0]);
    let e = uninstall(&found, &g.keep(), SystemTime::now()).unwrap_err().to_string();
    assert!(e.contains("Verify integrity"), "{e}");
    assert!(g.has("Paint_Data/Managed/PaintHeadTracking.dll") && g.has(&format!("{ASM}.original")));
    assert!(!g.keep().exists());

    // With no copy at all, the same.
    fs::remove_file(join(&g.root(), &format!("{ASM}.original"))).unwrap();
    let found = find(&cecil(), &g, "Paint.exe").unwrap();
    assert!(found.blocked[0].to_string().contains("no copy of it from before the patch"), "{}", found.blocked[0]);
}

#[test]
fn a_patched_copy_is_passed_over_for_a_clean_one_and_a_patched_assembly_alone_is_the_mod() {
    let g = Game::new();
    // Nothing of the mod's but its patch.
    write(&g.root(), ASM, b"code HeadTracking_Patched_Paint");
    let mut fast = b"code ".to_vec();
    fast.extend(utf16("HeadTracking_FastBoot"));
    write(&g.root(), &format!("{ASM}.original"), &fast);
    write(&g.root(), &format!("{ASM}.fastboot-backup"), b"clean code");
    let found = find(&cecil(), &g, "Paint.exe").expect("a patched assembly loads the mod");
    assert!(matches!(&found.steps[0], Step::Restore { backup, .. } if backup.ends_with("Assembly-CSharp.dll.fastboot-backup")), "{:#?}", found.steps);
    assert!(found.steps.iter().any(|s| matches!(s, Step::Remove { path, why } if path.to_string_lossy().ends_with(".original") && why.contains("never put back"))), "{:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(ASM), b"clean code");
    assert!(!g.has(&format!("{ASM}.original")) && !g.has(&format!("{ASM}.fastboot-backup")));
}

#[test]
fn a_clean_assembly_and_a_left_copy_are_not_an_installed_mod() {
    let g = Game::new();
    write(&g.root(), ASM, b"the game's code");
    write(&g.root(), &format!("{ASM}.original"), b"older code");
    assert_eq!(find(&cecil(), &g, "Paint.exe"), None);
}

#[test]
fn the_checked_in_table_takes_painscreek_out_without_touching_a_newer_clean_assembly() {
    let m = table().mods.iter().find(|m| m.repo == "the-painscreek-killings-headtracking").unwrap();
    let p = &m.patches[0];
    assert_eq!(p.target, "Painscreek_Data/Managed/Assembly-CSharp.dll");
    assert_eq!(p.markers, ["HeadTracking_FastBoot", "HeadTracking_Patched_Painscreek"]);
    assert!(p.backups.iter().any(|b| b.ends_with(".original")) && p.backups.iter().any(|b| b.ends_with(".fastboot-backup")));

    let g = Game::new();
    write(&g.root(), "Painscreek_Data/Managed/Assembly-CSharp.dll", b"the game's current code");
    write(&g.root(), "Painscreek_Data/Managed/Assembly-CSharp.dll.original", b"the game's older code");
    write(&g.root(), "Painscreek_Data/Managed/PainscreekHeadTracking.dll", b"the mod");
    write(&g.root(), "Painscreek_Data/Managed/CameraUnlock.Core.dll", b"core");
    write(&g.root(), "Painscreek_Data/Managed/HeadTracking_BOOT.log", b"boot");
    let found = find(table(), &g, "Painscreek.exe").expect("the mod is found");
    assert!(found.unsupported.is_empty() && found.blocked.is_empty(), "{found:#?}");
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Painscreek_Data/Managed/Assembly-CSharp.dll"), b"the game's current code");
    for f in ["Assembly-CSharp.dll.original", "PainscreekHeadTracking.dll", "CameraUnlock.Core.dll", "HeadTracking_BOOT.log"] {
        assert!(!g.has(&format!("Painscreek_Data/Managed/{f}")), "{f}");
    }
}

const ME: &str = "Game/ME1/Binaries/Win64";

/// An ASI mod whose installer renames the game's bink2w64.dll to bink2w64Hooked.dll, as Mass
/// Effect Legendary Edition's does, serving two games from one folder.
fn hooked() -> Table {
    let entry = |n: u32| {
        let d = format!("Game/ME{n}/Binaries/Win64");
        serde_json::json!({
            "repo": "mass-headtracking", "name": "Mass Head Tracking", "game": "Mass", "exe": format!("{d}/Mass{n}.exe"), "strategy": "AsiLoader",
            "files": [
                { "path": format!("{d}/bink2w64.dll"), "role": "proxy", "backup": true, "original": format!("{d}/bink2w64Hooked.dll") },
                { "path": format!("{d}/MassHeadTracking.asi"), "role": "plugin" }
            ],
            "loaders": [{ "kind": "AsiLoader", "detect": [format!("{d}/bink2w64Hooked.dll")], "files": [
                { "path": format!("{d}/bink2w64-x64.SHA512"), "sha256": sha(b"checksums") },
                { "path": format!("{d}/bink2w64.dll"), "sha256": sha(LOADER_HASH_OF) }
            ]}],
            "unsupported": []
        })
    };
    let t = serde_json::json!({ "schema": 2, "mods": [entry(1), entry(2)], "builds": {}, "vendored": { sha(LOADER_HASH_OF): "mass-headtracking/vendor/bink2w64.dll" } });
    parse(&t.to_string()).unwrap()
}

fn hooked_install(g: &Game, n: u32) {
    let d = format!("Game/ME{n}/Binaries/Win64");
    write(&g.root(), &format!("{d}/bink2w64.dll"), LOADER_HASH_OF);
    write(&g.root(), &format!("{d}/bink2w64Hooked.dll"), b"the game's bink");
    write(&g.root(), &format!("{d}/bink2w64-x64.SHA512"), b"checksums");
    write(&g.root(), &format!("{d}/MassHeadTracking.asi"), b"the mod");
}

#[test]
fn the_game_s_dll_comes_back_from_the_name_the_installer_moved_it_to() {
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"ASILoader","installed_by_us":true}}"#);
    hooked_install(&g, 1);
    let found = find(&hooked(), &g, &format!("{ME}/Mass1.exe")).expect("the mod is found");
    assert!(found.steps.iter().any(|s| matches!(s, Step::Restore { path, backup, .. } if path.ends_with("bink2w64.dll") && backup.ends_with("bink2w64Hooked.dll"))), "{:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(&format!("{ME}/bink2w64.dll")), b"the game's bink");
    for f in ["bink2w64Hooked.dll", "bink2w64-x64.SHA512", "MassHeadTracking.asi"] {
        assert!(!g.has(&format!("{ME}/{f}")), "{f}");
    }
    assert!(!g.has(".headtracking-state.json"));
}

#[test]
fn the_shared_install_record_stays_while_another_game_still_has_the_mod() {
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"ASILoader","installed_by_us":true}}"#);
    hooked_install(&g, 1);
    hooked_install(&g, 2);
    let found = find(&hooked(), &g, &format!("{ME}/Mass1.exe")).unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with(".headtracking-state.json") && l.why.contains("Mass2.exe")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.has(".headtracking-state.json"));
    // The second game still knows the loader is the mod's, and comes out whole.
    let found = find(&hooked(), &g, "Game/ME2/Binaries/Win64/Mass2.exe").unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read("Game/ME2/Binaries/Win64/bink2w64.dll"), b"the game's bink");
    assert!(!g.has(".headtracking-state.json"));
}

// Finds the DLLs Windows has in this PC's SystemRoot; on Linux they are in the game's Wine prefix, which the fixture has none of.
#[cfg(windows)]
#[test]
fn a_proxy_whose_moved_original_is_gone_stays_and_so_do_the_loader_s_files_beside_another_asi() {
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"ASILoader","installed_by_us":true}}"#);
    hooked_install(&g, 1);
    fs::remove_file(join(&g.root(), &format!("{ME}/bink2w64Hooked.dll"))).unwrap();
    let found = find(&hooked(), &g, &format!("{ME}/Mass1.exe")).unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("bink2w64.dll") && l.why.contains("not there to put back")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.has(&format!("{ME}/bink2w64.dll")) && !g.has(&format!("{ME}/MassHeadTracking.asi")));

    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"ASILoader","installed_by_us":true}}"#);
    hooked_install(&g, 1);
    write(&g.root(), &format!("{ME}/SomeoneElse.asi"), b"another author's mod");
    let found = find(&hooked(), &g, &format!("{ME}/Mass1.exe")).unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("bink2w64-x64.SHA512") && l.why.contains("stays with bink2w64.dll")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    for f in ["bink2w64.dll", "bink2w64Hooked.dll", "bink2w64-x64.SHA512", "SomeoneElse.asi"] {
        assert!(g.has(&format!("{ME}/{f}")), "{f}");
    }
}

#[test]
fn the_checked_in_table_puts_mass_effect_s_bink_back_from_bink2w64hooked() {
    for n in 1..=3 {
        let m = table().mods.iter().find(|m| m.exe == format!("Game/ME{n}/Binaries/Win64/MassEffect{n}.exe")).unwrap();
        let proxy = m.files.iter().find(|f| f.path.ends_with("/bink2w64.dll")).unwrap();
        assert!(proxy.backup);
        assert_eq!(proxy.original.as_deref(), Some(format!("Game/ME{n}/Binaries/Win64/bink2w64Hooked.dll").as_str()));
    }
}

#[test]
fn cyberpunk_s_tweak_outside_the_mod_folder_comes_out() {
    let g = Game::new();
    write(&g.root(), "red4ext/plugins/HeadTrackingAim.dll", b"aim");
    write(&g.root(), "r6/tweaks/HeadTracking_ProjectileBullets.yaml", b"bullets");
    write(&g.root(), "r6/tweaks/SomeoneElse.yaml", b"theirs");
    let found = find(table(), &g, "bin/x64/Cyberpunk2077.exe").expect("the mod is found");
    assert!(found.unsupported.is_empty(), "{:?}", found.unsupported);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("r6/tweaks/HeadTracking_ProjectileBullets.yaml") && !g.has("red4ext/plugins/HeadTrackingAim.dll"));
    assert!(g.has("r6/tweaks/SomeoneElse.yaml"));
}

#[test]
fn project_zomboid_s_site_config_goes_first_and_only_while_it_names_the_mod_s_jar() {
    let g = Game::new();
    write(&g.root(), "ProjectZomboidHeadTracking.jar", b"agent");
    write(&g.root(), "ProjectZomboid64.site.json", br#"{"classpath":["projectzomboid.jar","ProjectZomboidHeadTracking.jar"]}"#);
    let found = find(table(), &g, "ProjectZomboid64.exe").expect("the mod is found");
    assert!(found.unsupported.is_empty(), "{:?}", found.unsupported);
    assert!(found.steps[0].path().ends_with("ProjectZomboid64.site.json"), "{:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("ProjectZomboid64.site.json") && !g.has("ProjectZomboidHeadTracking.jar"));

    // Another site config is the player's.
    let g = Game::new();
    write(&g.root(), "ProjectZomboidHeadTracking.jar", b"agent");
    write(&g.root(), "ProjectZomboid64.site.json", br#"{"vmArgs":["-Xmx8g"]}"#);
    let found = find(table(), &g, "ProjectZomboid64.exe").unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("ProjectZomboid64.site.json")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.has("ProjectZomboid64.site.json"));

    // A site config left naming a jar that is gone stops the game, so it alone is the mod.
    let g = Game::new();
    write(&g.root(), "ProjectZomboid64.site.json", br#"{"classpath":["ProjectZomboidHeadTracking.jar"]}"#);
    let found = find(table(), &g, "ProjectZomboid64.exe").expect("the site config is the mod's");
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has("ProjectZomboid64.site.json"));
}

const UE: &str = "Lua/Binaries/Win64";

const MAIN_LUA: &[u8] = b"-- the mod's main.lua";

fn ue4ss() -> Table {
    let mut t = ue4ss_entry();
    t.builds.insert(sha(MAIN_LUA), "lua-headtracking/release/Lua-installer.zip!mod/Scripts/main.lua".into());
    t.builds.insert(sha(b""), "lua-headtracking/release/Lua-installer.zip!mod/enabled.txt".into());
    t
}

fn ue4ss_entry() -> Table {
    one_mod(serde_json::json!({
        "repo": "lua-headtracking", "name": "Lua Head Tracking", "game": "Lua", "exe": format!("{UE}/Lua-Win64-Shipping.exe"), "strategy": "UE4SS",
        "files": [
            { "path": format!("{UE}/Mods/HeadTracking/Scripts/main.lua"), "role": "plugin" },
            { "path": format!("{UE}/Mods/HeadTracking/enabled.txt"), "role": "config" }
        ],
        "loaders": [{ "kind": "UE4SS", "detect": [format!("{UE}/UE4SS.dll")], "mod_dirs": [format!("{UE}/Mods")], "files": [
            { "path": format!("{UE}/Mods/Keybinds/Scripts/main.lua"), "sha256": sha(b"keybinds") },
            { "path": format!("{UE}/Mods/mods.txt"), "sha256": sha(b"Keybinds : 1\r\n") },
            { "path": format!("{UE}/UE4SS.dll"), "sha256": sha(b"ue4ss") },
            { "path": format!("{UE}/dwmapi.dll"), "sha256": sha(b"proxy") }
        ]}],
        "unsupported": [],
        "edits": [{ "kind": "mods_txt", "path": format!("{UE}/Mods/mods.txt"), "name": "HeadTracking" }]
    }))
}

fn ue4ss_install(g: &Game, mods_txt: &[u8]) {
    write(&g.root(), &format!("{UE}/Mods/HeadTracking/Scripts/main.lua"), MAIN_LUA);
    write(&g.root(), &format!("{UE}/Mods/HeadTracking/enabled.txt"), b"");
    write(&g.root(), &format!("{UE}/Mods/Keybinds/Scripts/main.lua"), b"keybinds");
    write(&g.root(), &format!("{UE}/Mods/mods.txt"), mods_txt);
    write(&g.root(), &format!("{UE}/UE4SS.dll"), b"ue4ss");
    write(&g.root(), &format!("{UE}/dwmapi.dll"), b"proxy");
}

#[test]
fn the_mod_s_line_comes_out_of_mods_txt_and_the_other_lines_stay() {
    let g = Game::new();
    ue4ss_install(&g, b"Keybinds : 1\r\nHeadTracking : 1\r\nHeadTracking Extras : 1\r\n");
    let found = find(&ue4ss(), &g, &format!("{UE}/Lua-Win64-Shipping.exe")).expect("the mod is found");
    assert!(found.unsupported.is_empty(), "{:?}", found.unsupported);
    // Nothing says the mod installed UE4SS, so it stays, with the other mods it loads.
    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(&format!("{UE}/Mods/mods.txt")), b"Keybinds : 1\r\nHeadTracking Extras : 1\r\n");
    assert_eq!(fs::read(join(&done.kept, &format!("{UE}/Mods/mods.txt"))).unwrap(), b"Keybinds : 1\r\nHeadTracking : 1\r\nHeadTracking Extras : 1\r\n");
    assert!(!g.has(&format!("{UE}/Mods/HeadTracking")));
    assert!(g.has(&format!("{UE}/UE4SS.dll")) && g.has(&format!("{UE}/Mods/Keybinds/Scripts/main.lua")));
    assert!(fs::read_to_string(&done.log).unwrap().contains("rewrote"));
}

#[test]
fn ue4ss_the_mod_installed_comes_out_with_its_own_mods_unless_it_loads_another() {
    let state = br#"{"framework":{"type":"UE4SS","installed_by_us":true}}"#;
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", state);
    ue4ss_install(&g, b"Keybinds : 1\r\nHeadTracking : 1\r\n");
    let found = find(&ue4ss(), &g, &format!("{UE}/Lua-Win64-Shipping.exe")).unwrap();
    assert!(!found.steps.iter().any(|s| matches!(s, Step::Rewrite { .. })), "mods.txt goes whole: {:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    for f in ["UE4SS.dll", "dwmapi.dll", "Mods/mods.txt", "Mods/Keybinds/Scripts/main.lua", "Mods/HeadTracking/Scripts/main.lua"] {
        assert!(!g.has(&format!("{UE}/{f}")), "{f}");
    }
    assert!(g.has(&format!("{UE}/Lua-Win64-Shipping.exe")));

    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", state);
    ue4ss_install(&g, b"Keybinds : 1\r\nHeadTracking : 1\r\nTheirs : 1\r\n");
    write(&g.root(), &format!("{UE}/Mods/Theirs/Scripts/main.lua"), b"another author's mod");
    let found = find(&ue4ss(), &g, &format!("{UE}/Lua-Win64-Shipping.exe")).unwrap();
    assert!(found.left.iter().any(|l| l.why.contains("also loads") && l.why.contains("Theirs")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(&format!("{UE}/Mods/mods.txt")), b"Keybinds : 1\r\nTheirs : 1\r\n");
    assert!(g.has(&format!("{UE}/UE4SS.dll")) && g.has(&format!("{UE}/Mods/Theirs/Scripts/main.lua")));
}

#[test]
fn a_shared_file_that_changed_after_the_look_is_not_written_over() {
    let g = Game::new();
    ue4ss_install(&g, b"HeadTracking : 1\n");
    let found = find(&ue4ss(), &g, &format!("{UE}/Lua-Win64-Shipping.exe")).unwrap();
    write(&g.root(), &format!("{UE}/Mods/mods.txt"), b"HeadTracking : 1\nNew : 1\n");
    let e = uninstall(&found, &g.keep(), SystemTime::now()).unwrap_err().to_string();
    assert!(e.contains("changed after Headstart looked"), "{e}");
    assert_eq!(g.read(&format!("{UE}/Mods/mods.txt")), b"HeadTracking : 1\nNew : 1\n");
}

#[test]
fn the_checked_in_table_takes_the_pathless_s_line_out_of_mods_txt_and_knows_its_ue4ss() {
    let m = table().mods.iter().find(|m| m.repo == "the-pathless-headtracking").unwrap();
    assert!(matches!(&m.edits[..], [Edit::ModsTxt { path, name }] if path == "Pathless/Binaries/Win64/Mods/mods.txt" && name == "HeadTracking"));
    let l = m.loaders.iter().find(|l| l.kind.as_deref() == Some("UE4SS")).expect("UE4SS is in the table");
    assert_eq!(l.mod_dirs, ["Pathless/Binaries/Win64/Mods"]);
    assert!(l.files.iter().any(|f| f.path == "Pathless/Binaries/Win64/Mods/mods.txt"));
}

#[cfg(windows)]
#[test]
fn a_shim_s_copy_of_the_windows_dll_it_forwards_to_comes_out_with_it() {
    let windows = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32").join("dxgi.dll");
    let real = fs::read(&windows).unwrap();
    let d = "Ride/Binaries/Win64";
    let g = Game::new();
    write(&g.root(), &format!("{d}/dxgi.dll"), b"the mod's shim, CameraUnlock");
    write(&g.root(), &format!("{d}/dxgi.dll.backup"), b"the player's own dxgi");
    write(&g.root(), &format!("{d}/dxgi_orig.dll"), &real);
    write(&g.root(), &format!("{d}/RVThereYetHeadTracking.asi"), b"an older build");
    write(&g.root(), &format!("{d}/RVThereYetHeadTracking.log"), b"log");
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"None"}}"#);
    let found = find(table(), &g, &format!("{d}/Ride-Win64-Shipping.exe")).expect("the mod is found");
    assert!(found.unsupported.is_empty(), "{:?}", found.unsupported);
    assert!(found.steps.iter().any(|s| matches!(s, Step::Remove { path, why } if path.ends_with("dxgi_orig.dll") && why.contains("Windows' own"))), "{:#?}", found.steps);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(&format!("{d}/dxgi.dll")), b"the player's own dxgi");
    for f in ["dxgi.dll.backup", "dxgi_orig.dll", "RVThereYetHeadTracking.asi", "RVThereYetHeadTracking.log"] {
        assert!(!g.has(&format!("{d}/{f}")), "{f}");
    }
    assert!(!g.has(".headtracking-state.json"));

    // A file of that name that is not Windows' DLL is not shown to be the mod's.
    let g = Game::new();
    write(&g.root(), &format!("{d}/dxgi.dll"), b"the mod's shim, CameraUnlock");
    write(&g.root(), &format!("{d}/dxgi_orig.dll"), b"something else");
    let found = find(table(), &g, &format!("{d}/Ride-Win64-Shipping.exe")).unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("dxgi_orig.dll")), "{:#?}", found.left);
}

#[cfg(windows)]
#[test]
fn a_copy_of_the_windows_dll_alone_is_not_an_installed_mod() {
    let windows = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32").join("dxgi.dll");
    let g = Game::new();
    write(&g.root(), "Subnautica2/Binaries/Win64/dxgi_orig.dll", &fs::read(&windows).unwrap());
    assert_eq!(find(table(), &g, "Subnautica2/Binaries/Win64/Subnautica2-Win64-Shipping.exe"), None);
}

#[test]
fn the_beamng_mod_comes_out_of_beamng_s_user_folder_and_its_record_out_of_the_game_s() {
    let g = Game::new();
    let user = g.beamng();
    write(&user, "mods/BeamNGHeadTracking.zip", b"the mod");
    write(&user, "mods/someone-else.zip", b"theirs");
    write(&user, "HeadTracking.log", b"log");
    write(&user, "settings/headTracking.json", b"{}");
    write(&user, "settings/game-settings.ini", b"the player's");
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"BeamNGUserMods","installed_by_us":false}}"#);
    let found = find(table(), &g, "Bin64/BeamNG.drive.x64.exe").expect("the mod is found");
    assert_eq!(found.root, user);
    assert_eq!(found.place.to_string(), "BeamNG's user folder");
    assert_eq!(found.loads, ["mods/BeamNGHeadTracking.zip"]);
    assert!(found.unsupported.is_empty() && found.blocked.is_empty(), "{found:#?}");
    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    for f in ["mods/BeamNGHeadTracking.zip", "HeadTracking.log", "settings/headTracking.json"] {
        assert!(!join(&user, f).exists(), "{f}");
        assert!(join(&done.kept, f).is_file(), "{f} kept");
    }
    assert!(join(&user, "mods/someone-else.zip").exists() && join(&user, "settings/game-settings.ini").exists());
    assert!(!g.has(".headtracking-state.json"));
    assert!(join(&done.kept, "game-folder/.headtracking-state.json").is_file());
}

#[test]
fn what_the_beamng_mod_writes_is_not_reported_without_the_mod() {
    let g = Game::new();
    write(&g.beamng(), "HeadTracking.log", b"log");
    assert_eq!(find(table(), &g, "Bin64/BeamNG.drive.x64.exe"), None);
    let g = Game::new();
    assert_eq!(find(table(), &g, "Bin64/BeamNG.drive.x64.exe"), None, "no user folder at all");
}

#[test]
fn cyberpunk_s_hotkeys_come_out_of_cet_s_bindings_and_the_other_mods_stay() {
    let g = Game::new();
    write(&g.root(), "red4ext/plugins/HeadTrackingAim.dll", b"aim");
    let bindings = "bin/x64/plugins/cyber_engine_tweaks/bindings.json";
    write(&g.root(), bindings, br#"{"HeadTracking":{"toggle":35},"Other":{"open":112}}"#);
    write(&g.root(), &format!("{bindings}.bak"), br#"{"Other":{"open":112}}"#);
    let found = find(table(), &g, "bin/x64/Cyberpunk2077.exe").unwrap();
    let done = uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    let now: serde_json::Value = serde_json::from_slice(&g.read(bindings)).unwrap();
    assert_eq!(now, serde_json::json!({"Other":{"open":112}}));
    assert!(!g.has(&format!("{bindings}.bak")));
    assert!(join(&done.kept, bindings).is_file() && join(&done.kept, &format!("{bindings}.bak")).is_file());

    // Without the mod's section the file is not touched, and nor is its .bak.
    let g = Game::new();
    write(&g.root(), "red4ext/plugins/HeadTrackingAim.dll", b"aim");
    write(&g.root(), bindings, br#"{"Other":{"open":112}}"#);
    write(&g.root(), &format!("{bindings}.bak"), b"{}");
    let found = find(table(), &g, "bin/x64/Cyberpunk2077.exe").unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(bindings), br#"{"Other":{"open":112}}"#);
    assert!(g.has(&format!("{bindings}.bak")));

    // One Headstart cannot read is left alone.
    let g = Game::new();
    write(&g.root(), "red4ext/plugins/HeadTrackingAim.dll", b"aim");
    write(&g.root(), bindings, b"{ not json");
    let found = find(table(), &g, "bin/x64/Cyberpunk2077.exe").unwrap();
    assert!(found.left.iter().any(|l| l.path.ends_with("bindings.json")), "{:#?}", found.left);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert_eq!(g.read(bindings), b"{ not json");
}

#[test]
fn a_loader_the_mod_did_not_install_leaves_the_install_record_free_to_go() {
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"ASILoader","installed_by_us":false}}"#);
    hooked_install(&g, 1);
    let found = find(&hooked(), &g, &format!("{ME}/Mass1.exe")).unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(!g.has(".headtracking-state.json"), "{:#?}", found.left);
    for f in ["bink2w64.dll", "bink2w64Hooked.dll", "bink2w64-x64.SHA512"] {
        assert!(g.has(&format!("{ME}/{f}")), "{f}");
    }
}

#[test]
fn a_loader_with_a_binary_of_another_version_stays_whole() {
    let g = Game::new();
    write(&g.root(), ".headtracking-state.json", br#"{"framework":{"type":"UE4SS","installed_by_us":true}}"#);
    ue4ss_install(&g, b"HeadTracking : 1\r\n");
    write(&g.root(), &format!("{UE}/dwmapi.dll"), b"a newer proxy");
    let found = find(&ue4ss(), &g, &format!("{UE}/Lua-Win64-Shipping.exe")).unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    for f in ["UE4SS.dll", "dwmapi.dll", "Mods/Keybinds/Scripts/main.lua"] {
        assert!(g.has(&format!("{UE}/{f}")), "{f}");
    }
    assert!(!g.has(&format!("{UE}/Mods/HeadTracking/Scripts/main.lua")));
}

#[cfg(windows)]
#[test]
fn a_copy_of_the_windows_dll_stays_while_the_dll_at_its_proxy_s_name_stays() {
    let windows = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32").join("dxgi.dll");
    let d = "Ride/Binaries/Win64";
    let g = Game::new();
    write(&g.root(), &format!("{d}/dxgi.dll"), b"another author's dxgi");
    write(&g.root(), &format!("{d}/dxgi_orig.dll"), &fs::read(&windows).unwrap());
    write(&g.root(), &format!("{d}/RVThereYetHeadTracking.asi"), b"an older build");
    let found = find(table(), &g, &format!("{d}/Ride-Win64-Shipping.exe")).unwrap();
    assert_eq!(found.loads, [format!("{d}/RVThereYetHeadTracking.asi")]);
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.has(&format!("{d}/dxgi.dll")) && g.has(&format!("{d}/dxgi_orig.dll")));
    assert!(!g.has(&format!("{d}/RVThereYetHeadTracking.asi")));
}

// Makes a junction with cmd's mklink.
#[cfg(windows)]
#[test]
fn a_link_in_beamng_s_user_folder_is_not_gone_into_and_does_not_stop_the_look() {
    let g = Game::new();
    let user = g.beamng();
    let elsewhere = g.root().join("elsewhere");
    write(&elsewhere, "BeamNGHeadTracking.zip", b"the mod");
    fs::create_dir_all(&user).unwrap();
    let status = std::process::Command::new("cmd").args(["/c", "mklink", "/J"]).arg(user.join("mods")).arg(&elsewhere).output().unwrap();
    assert!(status.status.success(), "{status:?}");
    assert_eq!(find(table(), &g, "Bin64/BeamNG.drive.x64.exe"), None);
    write(&user, "settings/headTracking.json", b"{}");
    assert_eq!(find(table(), &g, "Bin64/BeamNG.drive.x64.exe"), None);
    // Taken out without the junction followed.
    fs::remove_dir(user.join("mods")).unwrap();
    assert!(elsewhere.join("BeamNGHeadTracking.zip").is_file());
}

#[test]
fn the_beamng_mods_folder_stays_once_the_mod_s_archive_is_out() {
    let g = Game::new();
    write(&g.beamng(), "mods/BeamNGHeadTracking.zip", b"the mod");
    let found = find(table(), &g, "Bin64/BeamNG.drive.x64.exe").unwrap();
    uninstall(&found, &g.keep(), SystemTime::now()).unwrap();
    assert!(g.beamng().join("mods").is_dir() && !g.beamng().join("mods/BeamNGHeadTracking.zip").exists());
}
