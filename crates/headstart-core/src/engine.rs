// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Which engine a game runs on, from evidence gathered off the running process:
//! loaded modules, files beside the executable, the install root's folders and the
//! executable's version info. Pure, so it is tested without a game.

use serde::Serialize;

use crate::locale::Msg;
use crate::msg;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum GameEngine {
    Unknown,
    UnrealEngine,
    UnrealEngine3,
    UnityMono,
    UnityIl2cpp,
    ReEngine,
    RedEngine,
    CreationEngine,
    OpenVr,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Confidence {
    None,
    Low,
    Medium,
    High,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct EngineMatch {
    pub engine: GameEngine,
    pub confidence: Confidence,
    pub evidence: Vec<String>,
}

impl EngineMatch {
    fn new(engine: GameEngine, confidence: Confidence, evidence: Vec<String>) -> Self {
        Self { engine, confidence, evidence }
    }

    pub fn unknown() -> Self {
        Self::new(GameEngine::Unknown, Confidence::None, Vec::new())
    }
}

/// What was observed about one process.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct Probe {
    pub executable_name: String,
    pub executable_directory: Option<String>,
    pub module_names: Vec<String>,
    pub sibling_names: Vec<String>,
    /// The DLLs and ASIs beside the executable that carry the CameraUnlock name in their
    /// bytes: a CameraUnlock head-tracking mod under another file name, such as Far Cry
    /// 6's, which stands in for the game's own tobii_gameintegration_x64.dll.
    pub marked_mods: Vec<String>,
    /// Set when a DLL beside the executable could not be read to look for that mark.
    /// Auto head tracking leaves such a game alone; the process is still probed and listed.
    pub mark_read_error: Option<String>,
    /// The Epic Online Services bootstrapper that starts this executable with Easy
    /// Anti-Cheat through EOS (Ready or Not's ReadyOrNot.exe), as its path: a `<name>.exe`
    /// with a `<name>.ini` whose ApplicationPath names this executable and whose
    /// NoOperation is not 1, beside the EOS services installer
    /// (EpicOnlineServicesInstaller.exe or InstallEOSServices.bat), in the executable's
    /// folder or one above it. The EOS SDK DLL alone is not anti-cheat and is not looked at.
    pub eos_anticheat: Option<String>,
    /// Set when a bootstrapper's ini beside the EOS services installer could not be read.
    /// Auto head tracking leaves such a game alone, since it could not rule out the anti-cheat.
    pub anticheat_read_error: Option<String>,
    /// The entries of the folders above the executable's that are named as Easy Anti-Cheat's
    /// or BattlEye's own files are (`anticheat_file`): an Unreal game keeps its executable in
    /// `<Game>\Binaries\Win64` and its anti-cheat's launcher and folder at the install root.
    pub anticheat_above: Vec<String>,
    /// The directories of the install root, two levels above the executable (the root
    /// of `Root\Binaries\Win64\Game.exe`), and their own subdirectories as `Dir/Sub`.
    pub root_directories: Vec<String>,
    pub company_name: Option<String>,
    pub product_name: Option<String>,
    pub file_description: Option<String>,
    /// Set when the executable refused to open and its version strings did not read from
    /// the running image either; the three above are then unknown, not absent.
    pub version_read_error: Option<String>,
    /// Set when the module list could not be read, never treated as "no modules".
    pub module_read_error: Option<String>,
    /// Windows refused the module list: the game may run as administrator.
    pub access_denied: bool,
    /// A 32-bit game, running under WOW64.
    pub x86: bool,
}

/// The engines Headstart's own code recognises, by the name a backend manifest's
/// `detector` uses for each.
pub(crate) const DETECTORS: &[(&str, GameEngine)] = &[
    ("unreal-engine", GameEngine::UnrealEngine),
    ("unreal-engine-3", GameEngine::UnrealEngine3),
    ("unity-mono", GameEngine::UnityMono),
    ("unity-il2cpp", GameEngine::UnityIl2cpp),
    ("re-engine", GameEngine::ReEngine),
    ("red-engine", GameEngine::RedEngine),
    ("creation-engine", GameEngine::CreationEngine),
    ("openvr", GameEngine::OpenVr),
];

pub(crate) fn label(engine: GameEngine) -> &'static str {
    match engine {
        GameEngine::UnrealEngine => "Unreal Engine 4/5",
        GameEngine::UnrealEngine3 => "Unreal Engine 3",
        GameEngine::UnityMono => "Unity (Mono)",
        GameEngine::UnityIl2cpp => "Unity (IL2CPP)",
        GameEngine::ReEngine => "RE Engine",
        GameEngine::RedEngine => "REDengine",
        GameEngine::CreationEngine => "Creation Engine",
        GameEngine::OpenVr => "OpenVR",
        GameEngine::Unknown => "Unknown engine",
    }
}

const RE_ENGINE_EXES: &[&str] = &[
    "re2.exe", "re3.exe", "re4.exe", "re7.exe", "re8.exe", "residentevil2.exe", "residentevil3.exe",
    "residentevil4.exe", "residentevil7.exe", "residentevilvillage.exe", "residentevilrequiem.exe", "re9.exe",
    "dmc5.exe", "mhrise.exe", "monsterhunterrise.exe", "sf6.exe",
];
const RED_ENGINE_EXES: &[&str] = &["cyberpunk2077.exe", "witcher3.exe"];
const CREATION_EXES: &[&str] =
    &["skyrimse.exe", "skyrim.exe", "fallout4.exe", "falloutnv.exe", "fallout3.exe", "starfield.exe"];

fn eq_ci(a: &str, b: &str) -> bool {
    a.eq_ignore_ascii_case(b)
}

fn contains_ci(haystack: Option<&str>, needle: &str) -> bool {
    haystack.is_some_and(|h| h.to_ascii_lowercase().contains(&needle.to_ascii_lowercase()))
}

// Compared as bytes: a cut inside a multi-byte character would panic on str.
pub(crate) fn ends_with_ci(s: &str, suffix: &str) -> bool {
    let (s, suffix) = (s.as_bytes(), suffix.as_bytes());
    s.len() >= suffix.len() && s[s.len() - suffix.len()..].eq_ignore_ascii_case(suffix)
}

pub(crate) fn starts_with_ci(s: &str, prefix: &str) -> bool {
    let (s, prefix) = (s.as_bytes(), prefix.as_bytes());
    s.len() >= prefix.len() && s[..prefix.len()].eq_ignore_ascii_case(prefix)
}

fn in_list(list: &[String], name: &str) -> bool {
    list.iter().any(|n| eq_ci(n, name))
}

/// Whether a file of this name is loaded in the game or sits beside its executable.
fn has_file(probe: &Probe, name: &str) -> bool {
    in_list(&probe.module_names, name) || in_list(&probe.sibling_names, name)
}

/// Strong module signatures first, then folder and executable-name heuristics. Nothing
/// matching gives `Unknown`; it never guesses.
pub fn identify(probe: &Probe) -> EngineMatch {
    unity(probe)
        .or_else(|| unreal3(probe))
        .or_else(|| unreal(probe))
        .or_else(|| known_title(probe))
        .or_else(|| openvr(probe))
        .unwrap_or_else(EngineMatch::unknown)
}

fn unity(probe: &Probe) -> Option<EngineMatch> {
    let exe = probe.executable_name.as_str();
    let has_unity_player = has_file(probe, "UnityPlayer.dll");
    let has_game_assembly = has_file(probe, "GameAssembly.dll");
    let mono = probe
        .module_names
        .iter()
        .chain(&probe.sibling_names)
        .find(|n| starts_with_ci(n, "mono-2.0") || eq_ci(n, "mono.dll"));
    // Unity names its data folder after the executable; a store build's platform_data is not one.
    let stem = exe.rsplit_once('.').map_or(exe, |(stem, _)| stem);
    let data_dir = format!("{stem}_Data");
    let has_data_dir = in_list(&probe.sibling_names, &data_dir);
    if !(has_unity_player || has_game_assembly || has_data_dir) {
        return None;
    }
    let confidence = if has_unity_player { Confidence::High } else { Confidence::Medium };
    let mut evidence = Vec::new();
    if has_unity_player {
        evidence.push("module UnityPlayer.dll".to_string());
    }
    if has_data_dir {
        evidence.push(format!("sibling {data_dir} folder"));
    }
    if has_game_assembly {
        evidence.push("module GameAssembly.dll (IL2CPP)".to_string());
        return Some(EngineMatch::new(GameEngine::UnityIl2cpp, confidence, evidence));
    }
    if let Some(mono) = mono {
        evidence.push(format!("Mono runtime ({mono})"));
    }
    Some(EngineMatch::new(GameEngine::UnityMono, confidence, evidence))
}

fn unreal3(probe: &Probe) -> Option<EngineMatch> {
    // Cooked* content folders are where UE3 puts a game's packages; UE4 and UE5 cook into Content/Paks.
    let cooked = probe.root_directories.iter().find(|d| {
        d.split_once('/').is_some_and(|(_, sub)| starts_with_ci(sub, "Cooked"))
    })?;
    if !in_list(&probe.root_directories, "Engine") {
        return None;
    }
    let mut evidence = vec![format!("install root holds 'Engine' and '{cooked}' (UE3 cooked content)")];
    if in_list(&probe.sibling_names, "UE3ShaderCompileWorker.exe") {
        evidence.push("sibling UE3ShaderCompileWorker.exe".to_string());
    }
    Some(EngineMatch::new(GameEngine::UnrealEngine3, Confidence::High, evidence))
}

fn unreal(probe: &Probe) -> Option<EngineMatch> {
    let exe = probe.executable_name.as_str();
    let mut evidence = Vec::new();
    let mut strong = false;
    if ends_with_ci(exe, "-Win64-Shipping.exe") || ends_with_ci(exe, "-WinGDK-Shipping.exe") {
        evidence.push(format!("executable name '{exe}' (UE shipping pattern)"));
        strong = true;
    }
    if has_file(probe, "UE4SS.dll") {
        evidence.push("module UE4SS.dll".to_string());
        strong = true;
    }
    if in_list(&probe.sibling_names, "Engine") {
        evidence.push("sibling 'Engine' directory".to_string());
    }
    // A packaged UE4 or UE5 game keeps its binaries and its .pak files side by side
    // under the project folder, whatever the executable is called. A Microsoft Store
    // (GDK) build keeps them in Binaries/WinGDK: Halo: Campaign Evolved's
    // Meteorite\Binaries\WinGDK\HaloCampaignEvolved.exe.
    let binaries = ["Binaries/Win64", "Binaries/WinGDK"].into_iter().find(|b| in_list(&probe.root_directories, b));
    if let Some(binaries) = binaries.filter(|_| in_list(&probe.root_directories, "Content/Paks")) {
        evidence.push(format!("install root holds '{binaries}' and 'Content/Paks' (UE packaged layout)"));
        strong = true;
    }
    if contains_ci(probe.product_name.as_deref(), "Unreal") || contains_ci(probe.file_description.as_deref(), "Unreal") {
        evidence.push("version-info mentions Unreal".to_string());
        strong = true;
    }
    if evidence.is_empty() {
        return None;
    }
    let confidence = if strong { Confidence::High } else { Confidence::Medium };
    Some(EngineMatch::new(GameEngine::UnrealEngine, confidence, evidence))
}

/// An engine known by the name of the game's executable.
fn known_title(probe: &Probe) -> Option<EngineMatch> {
    let exe = probe.executable_name.as_str();
    let known = |list: &[&str]| list.iter().any(|n| eq_ci(n, exe));
    let (engine, title) = if known(RE_ENGINE_EXES) || contains_ci(probe.product_name.as_deref(), "RE ENGINE") {
        (GameEngine::ReEngine, "RE Engine")
    } else if known(RED_ENGINE_EXES) {
        (GameEngine::RedEngine, "RED Engine")
    } else if known(CREATION_EXES) {
        (GameEngine::CreationEngine, "Creation/Gamebryo")
    } else {
        return None;
    };
    Some(EngineMatch::new(engine, Confidence::Medium, vec![format!("executable '{exe}' is a known {title} title")]))
}

fn openvr(probe: &Probe) -> Option<EngineMatch> {
    has_file(probe, "openvr_api.dll").then(|| {
        EngineMatch::new(GameEngine::OpenVr, Confidence::Medium, vec!["openvr_api.dll present (proxy backend viable)".to_string()])
    })
}

/// A head-tracking mod that is running in the game, or will be on its next start: a
/// HeadTracking module loaded in it, one beside its executable for the loader to pick
/// up, or a DLL there that carries the CameraUnlock name under another file name
/// (`marked_mods`). Settings and logs a removed mod leaves behind (CameraUnlock.ini,
/// HeadTracking.ini), a winmm.dll loader with nothing left to load, and Headstart's own
/// backends (`ours`) do not count.
pub fn installed_mod(probe: &Probe, ours: &dyn Fn(&str) -> bool) -> Option<String> {
    const MARK: &[u8] = b"headtracking";
    let is_mod = |n: &&String| {
        n.as_bytes().windows(MARK.len()).any(|w| w.eq_ignore_ascii_case(MARK))
            && !ours(n)
            && [".dll", ".asi"].iter().any(|ext| ends_with_ci(n, ext))
    };
    probe
        .module_names
        .iter()
        .find(is_mod)
        .or_else(|| probe.sibling_names.iter().find(is_mod))
        .or_else(|| probe.marked_mods.iter().find(|n| !ours(n)))
        .cloned()
}

/// The anti-cheat a module, file or folder of a game is part of, by its name: Easy
/// Anti-Cheat's EasyAntiCheat* and start_protected_game.exe, BattlEye's BEClient*, BEService*,
/// BattlEye folder and <game>_BE.exe launcher.
pub(crate) fn anticheat_file(name: &str) -> Option<&'static str> {
    if starts_with_ci(name, "EasyAntiCheat") || eq_ci(name, "start_protected_game.exe") {
        return Some("Easy Anti-Cheat");
    }
    if starts_with_ci(name, "BEClient") || starts_with_ci(name, "BEService") || eq_ci(name, "BattlEye") || ends_with_ci(name, "_BE.exe") {
        return Some("BattlEye");
    }
    None
}

/// The anti-cheat a game ships with, from its loaded modules, the files beside its
/// executable and in the folders above it (`Probe::anticheat_above`), and an EOS bootstrapper
/// that starts it (`Probe::eos_anticheat`). Headstart never loads its backend into one of these
/// on its own.
pub fn anticheat(probe: &Probe) -> Option<&'static str> {
    if probe.eos_anticheat.is_some() {
        return Some("Easy Anti-Cheat");
    }
    probe.module_names.iter().chain(&probe.sibling_names).chain(&probe.anticheat_above).find_map(|name| anticheat_file(name))
}

type RefusedGame = (&'static str, fn() -> Msg);

/// Games Headstart never loads into, whatever their profile or engine, by executable name
/// (any case), and why.
const REFUSED_GAMES: &[RefusedGame] = &[
    // The owner's order of 2026-11-07: the game locked up his PC and needed a reboot.
    ("DX2Main.exe", || msg!("guard.refused.deus_ex_invisible_war")),
    // The owner's order of 2026-11-08: support removed out of respect for the developer's stance on AI.
    ("tld.exe", || msg!("guard.refused.the_long_dark")),
    // The owner's order of 2026-12-06: SEGA bans for outside tools, and its own anti-cheat, built
    // into the exe, cannot be read, so no gate or warning can say a run is safe.
    ("SonicRacingCrossWorldsSteam.exe", || msg!("guard.refused.sonic_racing")),
];

/// Why Headstart never loads into a game whose executable is named `exe_name`, when
/// `REFUSED_GAMES` names it.
pub fn refused_exe(exe_name: &str) -> Option<Msg> {
    REFUSED_GAMES.iter().find(|(exe, _)| eq_ci(exe_name, exe)).map(|(_, why)| why())
}

/// TruckersMP's modules in Euro Truck Simulator 2 and American Truck Simulator. Its launcher
/// loads them into the game before the game's own code runs (update.ets2mp.com/files.json and
/// truckersmp-cli's truckersmp-cli.c, both read 2026-12-21). Its rule 2.1 bans players for
/// "any kind of tool to change gameplay", for six months or for good. The plugin those games load
/// keeps the same names (native/prism3d/src/truckersmp.h).
const TRUCKERSMP_MODULES: &[&str] = &["core_ets2mp.dll", "core_atsmp.dll"];

/// Whether TruckersMP is among a game's loaded modules.
pub fn truckersmp_in(module_names: &[String]) -> bool {
    TRUCKERSMP_MODULES.iter().any(|m| in_list(module_names, m))
}

/// Why Headstart never loads into the game in `probe`: `refused_exe` of it, or TruckersMP
/// running in it.
pub fn refused_game(probe: &Probe) -> Option<Msg> {
    refused_exe(&probe.executable_name)
        .or_else(|| truckersmp_in(&probe.module_names).then(|| msg!("guard.refused.truckersmp")))
}

/// Why Headstart will not load into the game in `probe` even by hand: a game it refuses
/// outright (`refused_game`), the anti-cheat its files show (`anticheat`), or a
/// module list or bootstrapper ini it could not read to rule one out.
pub fn anticheat_refusal(probe: &Probe) -> Option<Msg> {
    if let Some(why) = refused_game(probe) {
        return Some(why);
    }
    if let Some(ac) = anticheat(probe) {
        return Some(msg!("guard.ships", anticheat = ac));
    }
    unchecked_for_anticheat(probe)
}

/// Why the game in `probe` could not be checked for anti-cheat: its module list or its
/// bootstrapper ini did not read, so what is loaded in it or what it starts is unknown.
pub fn unchecked_for_anticheat(probe: &Probe) -> Option<Msg> {
    let unread = probe.module_read_error.as_ref().or(probe.anticheat_read_error.as_ref())?;
    let why = if probe.access_denied { msg!("guard.unchecked_admin") } else { msg!("guard.unchecked_files") };
    Some(why.because(unread))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn probe(exe: &str) -> Probe {
        Probe { executable_name: exe.to_string(), executable_directory: Some(r"C:\game".to_string()), ..Probe::default() }
    }

    fn strings(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn unity_player_module_is_unity_mono() {
        let m = identify(&Probe { module_names: strings(&["UnityPlayer.dll"]), ..probe("game.exe") });
        assert_eq!(m.engine, GameEngine::UnityMono);
        assert_eq!(m.confidence, Confidence::High);
    }

    #[test]
    fn a_data_folder_not_named_for_the_exe_is_not_unity() {
        let m = identify(&Probe { sibling_names: strings(&["platform_data", "base"]), ..probe("TheGreatCircle.exe") });
        assert_ne!(m.engine, GameEngine::UnityMono);
        let m = identify(&Probe { sibling_names: strings(&["wobbly life_data"]), ..probe("Wobbly Life.exe") });
        assert_eq!(m.engine, GameEngine::UnityMono);
    }

    #[test]
    fn the_evidence_names_the_mono_runtime_loaded() {
        let m = identify(&Probe { module_names: strings(&["UnityPlayer.dll", "mono.dll"]), ..probe("ObraDinn.exe") });
        assert!(m.evidence.contains(&"Mono runtime (mono.dll)".to_string()), "{:?}", m.evidence);
    }

    #[test]
    fn game_assembly_is_il2cpp_not_mono() {
        let m = identify(&Probe { module_names: strings(&["UnityPlayer.dll", "GameAssembly.dll"]), ..probe("game.exe") });
        assert_eq!(m.engine, GameEngine::UnityIl2cpp);
    }

    #[test]
    fn data_folder_alone_is_unity_at_medium() {
        let m = identify(&Probe { sibling_names: strings(&["Subnautica_Data"]), ..probe("Subnautica.exe") });
        assert_eq!(m.engine, GameEngine::UnityMono);
        assert_eq!(m.confidence, Confidence::Medium);
    }

    #[test]
    fn shipping_executable_name_is_unreal() {
        let m = identify(&probe("Abzu-Win64-Shipping.exe"));
        assert_eq!(m.engine, GameEngine::UnrealEngine);
        assert_eq!(m.confidence, Confidence::High);
    }

    #[test]
    fn cooked_content_under_the_install_root_is_unreal3() {
        let m = identify(&Probe {
            sibling_names: strings(&["UE3ShaderCompileWorker.exe", "binkw64.dll"]),
            root_directories: strings(&["Binaries", "Engine", "Engine/Config", "OLGame", "OLGame/Config", "OLGame/CookedPCConsole"]),
            ..probe("OLGame.exe")
        });
        assert_eq!(m.engine, GameEngine::UnrealEngine3);
        assert_eq!(m.confidence, Confidence::High);
        assert_eq!(m.evidence.len(), 2);
    }

    #[test]
    fn ue4_content_layout_is_not_unreal3() {
        let m = identify(&Probe {
            root_directories: strings(&["Engine", "Engine/Binaries", "Abzu", "Abzu/Content"]),
            ..probe("Abzu-Win64-Shipping.exe")
        });
        assert_eq!(m.engine, GameEngine::UnrealEngine);
    }

    #[test]
    fn ue4ss_module_is_unreal() {
        let m = identify(&Probe { module_names: strings(&["UE4SS.dll"]), ..probe("ThePathless.exe") });
        assert_eq!(m.engine, GameEngine::UnrealEngine);
    }

    #[test]
    fn lone_engine_folder_is_unreal_at_medium() {
        let m = identify(&Probe { sibling_names: strings(&["Engine"]), ..probe("Game.exe") });
        assert_eq!(m.engine, GameEngine::UnrealEngine);
        assert_eq!(m.confidence, Confidence::Medium);
    }

    #[test]
    fn version_info_mentioning_unreal_is_unreal() {
        let m = identify(&Probe { product_name: Some("Unreal Engine".to_string()), ..probe("Game.exe") });
        assert_eq!(m.engine, GameEngine::UnrealEngine);
        assert_eq!(m.confidence, Confidence::High);
    }

    #[test]
    fn known_re_engine_executable_is_re_engine() {
        assert_eq!(identify(&probe("re4.exe")).engine, GameEngine::ReEngine);
    }

    #[test]
    fn resident_evil_requiems_re9_exe_is_re_engine() {
        assert_eq!(identify(&probe("re9.exe")).engine, GameEngine::ReEngine);
    }

    #[test]
    fn monster_hunter_rise_is_re_engine() {
        // Its version info, read on 2026-11-07, says ProductName "Monster Hunter Rise" and nothing of the engine.
        let m = identify(&Probe { product_name: Some("Monster Hunter Rise".to_string()), ..probe("MonsterHunterRise.exe") });
        assert_eq!(m.engine, GameEngine::ReEngine);
    }

    #[test]
    fn known_red_engine_executable_is_red_engine() {
        assert_eq!(identify(&probe("Cyberpunk2077.exe")).engine, GameEngine::RedEngine);
    }

    #[test]
    fn known_creation_executable_is_creation() {
        assert_eq!(identify(&probe("SkyrimSE.exe")).engine, GameEngine::CreationEngine);
    }

    #[test]
    fn openvr_dll_is_openvr() {
        assert_eq!(identify(&Probe { sibling_names: strings(&["openvr_api.dll"]), ..probe("game.exe") }).engine, GameEngine::OpenVr);
    }

    #[test]
    fn unity_wins_over_openvr_dll_when_both_present() {
        let m = identify(&Probe {
            module_names: strings(&["UnityPlayer.dll"]),
            sibling_names: strings(&["openvr_api.dll"]),
            ..probe("game.exe")
        });
        assert_eq!(m.engine, GameEngine::UnityMono);
    }

    #[test]
    fn product_info_is_re_engine_without_a_known_exe_name() {
        let m = identify(&Probe { product_name: Some("RE ENGINE".to_string()), ..probe("newgame.exe") });
        assert_eq!(m.engine, GameEngine::ReEngine);
    }

    #[test]
    fn nothing_matching_is_unknown() {
        let m = identify(&Probe { module_names: strings(&["kernel32.dll"]), ..probe("randomtool.exe") });
        assert_eq!(m.engine, GameEngine::Unknown);
        assert_eq!(m.confidence, Confidence::None);
        assert!(m.evidence.is_empty());
    }

    #[test]
    fn every_engine_but_unknown_has_a_detector_name() {
        for e in [
            GameEngine::UnrealEngine,
            GameEngine::UnrealEngine3,
            GameEngine::UnityMono,
            GameEngine::UnityIl2cpp,
            GameEngine::ReEngine,
            GameEngine::RedEngine,
            GameEngine::CreationEngine,
            GameEngine::OpenVr,
        ] {
            assert_eq!(DETECTORS.iter().filter(|(_, d)| *d == e).count(), 1, "{e:?}");
        }
        assert!(DETECTORS.iter().all(|(_, d)| *d != GameEngine::Unknown));
    }

    #[test]
    fn a_packaged_ue_layout_is_unreal_whatever_the_exe_is_called() {
        let p = Probe {
            executable_name: "Wonderlands.exe".into(),
            root_directories: vec!["Binaries/Win64".into(), "Binaries".into(), "Content/Paks".into(), "Content".into()],
            ..Probe::default()
        };
        let m = identify(&p);
        assert_eq!(m.engine, GameEngine::UnrealEngine);
        assert_eq!(m.confidence, Confidence::High);
        let only_paks = Probe { root_directories: vec!["Content/Paks".into()], ..p };
        assert_eq!(identify(&only_paks).engine, GameEngine::Unknown);
        let gdk = Probe {
            executable_name: "HaloCampaignEvolved.exe".into(),
            root_directories: vec!["Binaries/WinGDK".into(), "Binaries".into(), "Content/Paks".into(), "Content".into()],
            ..Probe::default()
        };
        let m = identify(&gdk);
        assert_eq!(m.engine, GameEngine::UnrealEngine);
        assert_eq!(m.confidence, Confidence::High);
    }

    #[test]
    fn finds_a_head_tracking_mod_that_loads_not_what_one_left_behind() {
        let ours = |n: &str| n.eq_ignore_ascii_case("UniversalHeadTracking.Unreal.dll");
        let installed_mod = |p: &Probe| super::installed_mod(p, &ours);
        let mut p = Probe {
            sibling_names: vec!["winmm.dll".into(), "CameraUnlock.ini".into(), "TheAscentHeadTracking.asi".into()],
            ..Probe::default()
        };
        assert_eq!(installed_mod(&p).as_deref(), Some("TheAscentHeadTracking.asi"));
        p.sibling_names = vec!["winmm.dll".into(), "CameraUnlock.ini".into(), "HeadTracking.ini".into(), "HeadTracking.log".into()];
        assert_eq!(installed_mod(&p), None);
        p.module_names = vec!["Game.exe".into(), "DishonoredHeadTracking.dll".into()];
        assert_eq!(installed_mod(&p).as_deref(), Some("DishonoredHeadTracking.dll"));
        p.module_names = vec!["Game.exe".into(), "UniversalHeadTracking.Unreal.dll".into()];
        assert_eq!(installed_mod(&p), None);
    }

    #[test]
    fn finds_a_head_tracking_mod_under_another_dll_name() {
        // Far Cry 6's mod is its tobii_gameintegration_x64.dll; the game's own Tobii DLL
        // has the same name, so only the file's bytes tell them apart.
        let ours = |n: &str| n.eq_ignore_ascii_case("UniversalHeadTracking.Dunia.dll");
        let mut p = Probe {
            sibling_names: vec!["tobii_gameintegration_x64.dll".into(), "CameraUnlock.ini".into(), "FarCry6HeadTracking.ini".into()],
            ..Probe::default()
        };
        assert_eq!(installed_mod(&p, &ours), None);
        p.marked_mods = vec!["tobii_gameintegration_x64.dll".into()];
        assert_eq!(installed_mod(&p, &ours).as_deref(), Some("tobii_gameintegration_x64.dll"));
        p.marked_mods = vec!["UniversalHeadTracking.Dunia.dll".into()];
        assert_eq!(installed_mod(&p, &ours), None);
    }

    #[test]
    fn finds_anticheat_beside_the_game_or_loaded_in_it() {
        let mut p = Probe { sibling_names: vec!["EasyAntiCheat".into()], ..Probe::default() };
        assert_eq!(anticheat(&p), Some("Easy Anti-Cheat"));
        p.sibling_names = vec!["start_protected_game.exe".into()];
        assert_eq!(anticheat(&p), Some("Easy Anti-Cheat"));
        p.sibling_names = vec![];
        p.module_names = vec!["BEClient_x64.dll".into()];
        assert_eq!(anticheat(&p), Some("BattlEye"));
        p.module_names = vec!["kernel32.dll".into(), "Engine".into()];
        assert_eq!(anticheat(&p), None);
        p.sibling_names = vec!["Game_BE.exe".into()];
        assert_eq!(anticheat(&p), Some("BattlEye"));
        p.sibling_names = vec![];
        p.anticheat_above = vec!["start_protected_game.exe".into()];
        assert_eq!(anticheat(&p), Some("Easy Anti-Cheat"));
        assert!(anticheat_refusal(&p).is_some_and(|r| r.to_string().contains("ships Easy Anti-Cheat")));
    }

    #[test]
    fn an_eos_bootstrapper_is_easy_anticheat_and_the_eos_sdk_is_not() {
        let mut p = Probe {
            module_names: vec!["EOSSDK-Win64-Shipping.dll".into()],
            sibling_names: vec!["RedpointEOS".into(), "ReadyOrNotSteam-Win64-Shipping.exe".into()],
            ..Probe::default()
        };
        assert_eq!(anticheat(&p), None);
        assert_eq!(anticheat_refusal(&p), None);
        p.eos_anticheat = Some(r"D:\Ready Or Not\ReadyOrNot.exe".into());
        assert_eq!(anticheat(&p), Some("Easy Anti-Cheat"));
        assert!(anticheat_refusal(&p).is_some_and(|r| r.to_string().contains("ships Easy Anti-Cheat")));
        p.eos_anticheat = None;
        p.anticheat_read_error = Some("denied".into());
        assert!(anticheat_refusal(&p).is_some_and(|r| r.to_string().contains("could not check the game for anti-cheat, so it will not load into it (denied)")));
    }

    #[test]
    fn a_game_whose_module_list_did_not_read_is_refused_as_unchecked() {
        let mut p = probe("Game.exe");
        assert_eq!(anticheat_refusal(&p), None);
        p.module_read_error = Some("module list unreadable".into());
        assert_eq!(
            anticheat_refusal(&p),
            Some(msg!("guard.unchecked_files").because("module list unreadable"))
        );
        p.access_denied = true;
        assert_eq!(anticheat_refusal(&p).unwrap().key, "guard.unchecked_admin");
    }

    #[test]
    fn deus_ex_invisible_war_is_refused_by_its_executable_in_any_case() {
        for exe in ["DX2Main.exe", "DX2Main.EXE", "dx2main.exe"] {
            let p = probe(exe);
            let why = refused_game(&p).unwrap_or_else(|| panic!("{exe} is not refused"));
            assert!(why.to_string().contains("Deus Ex: Invisible War locks up the PC"), "{why}");
            assert_eq!(anticheat_refusal(&p), Some(why));
        }
        assert_eq!(refused_game(&probe("T3Main.exe")), None);
        assert_eq!(refused_game(&probe("DX2Main.exe.bak")), None);
    }

    #[test]
    fn the_long_dark_is_refused() {
        let why = refused_game(&probe("tld.exe")).expect("tld.exe is not refused").to_string();
        assert!(why.contains("The Long Dark"), "{why}");
    }

    #[test]
    fn sonic_racing_crossworlds_is_refused() {
        let why = refused_game(&probe("SonicRacingCrossWorldsSteam.exe")).expect("Sonic Racing is not refused").to_string();
        assert!(why.contains("SEGA can ban"), "{why}");
    }

    #[test]
    fn the_truck_simulators_are_refused_only_while_truckersmp_is_in_them() {
        for (exe, module) in [("eurotrucks2.exe", "core_ets2mp.dll"), ("amtrucks.exe", "CORE_ATSMP.DLL")] {
            let p = Probe { module_names: strings(&["kernel32.dll", module]), ..probe(exe) };
            let why = refused_game(&p).unwrap_or_else(|| panic!("{exe} with {module} is not refused"));
            assert!(why.to_string().contains("TruckersMP can ban"), "{why}");
            assert_eq!(anticheat_refusal(&p), Some(why));
            assert_eq!(refused_game(&Probe { module_names: strings(&["kernel32.dll", "steam_api64.dll"]), ..probe(exe) }), None);
        }
    }

    #[test]
    fn a_refused_game_is_refused_ahead_of_anticheat_and_an_unread_bootstrapper() {
        let p = Probe { module_names: strings(&["EasyAntiCheat_x86.dll"]), anticheat_read_error: Some("denied".into()), ..probe("DX2Main.exe") };
        assert!(anticheat_refusal(&p).is_some_and(|r| r.to_string().contains("locks up the PC")));
    }
}
