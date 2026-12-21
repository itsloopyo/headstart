// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Which backends draw the player's GameFov ([View] GameFov, cameraunlock-core
//! data/config-schema.json): the field of view the game is drawn at, in vertical degrees, 0 for
//! the game's own. A backend that draws it changes the picture's FOV in its camera hook
//! (native/common/src/game_fov.h, or the Unity Mono host's Settings), keeping every zoomed view's
//! ratio to the game's own. A backend that cannot says why, and a game it loads into shows the
//! row as the game's own only. A profile for a backend that draws it can keep the game's own FOV
//! with `[view] keep_game_fov`, its reason shown on the row the same way (prefs/game.rs).

use std::path::Path;

use crate::engine::GameEngine;

/// What a backend does with GameFov.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Support {
    /// The camera hook draws at GameFov, and every reticle it projects uses that FOV.
    Draws,
    /// The game keeps its own FOV, for the reason given, in a player's words.
    OwnOnly(&'static str),
    /// The camera hook draws at GameFov in the games whose profiles are named (file stems under
    /// the backend's profiles/), and every other game keeps its own FOV for the reason given.
    Games(&'static [&'static str], &'static str),
}

/// Every backend by its manifest name. The tests pin the list to native/*/manifest.toml and each
/// `Draws` to a backend whose source steps a `FovOverride`.
const BACKENDS: &[(&str, Support)] = &[
    ("4a", Support::Draws),
    ("anvil", Support::OwnOnly(NOT_YET)),
    ("arx", Support::OwnOnly(NOT_YET)),
    ("asobo", Support::Draws),
    ("asura", Support::OwnOnly(NOT_YET)),
    ("aurora", Support::Draws),
    ("avalanche1", Support::OwnOnly(NOT_YET)),
    ("avalanche2", Support::OwnOnly(NOT_YET)),
    ("bedrock", Support::OwnOnly(NOT_YET)),
    ("bondi", Support::Draws),
    ("bugbear", Support::OwnOnly(NOT_YET)),
    ("cathode", Support::OwnOnly(NOT_YET)),
    ("cdc", Support::OwnOnly(NOT_YET)),
    ("creation", Support::OwnOnly(NOT_YET)),
    ("criterion", Support::OwnOnly(NOT_YET)),
    ("cry", Support::Draws),
    ("ctg", Support::OwnOnly(NOT_YET)),
    ("dark", Support::OwnOnly(NOT_YET)),
    ("dawn", Support::OwnOnly(NOT_YET)),
    ("decima", Support::OwnOnly(NOT_YET)),
    ("dunia", Support::OwnOnly(NOT_YET)),
    ("evolution", Support::OwnOnly(NOT_YET)),
    // Dying Light's camera takes an FOV through [view] set_fov; the other profiles (the STALKER games, Dying Light 2) name no such function.
    ("exported", Support::Games(&["DyingLight"], NOT_YET)),
    ("frostbite", Support::OwnOnly(NOT_YET)),
    ("gamebryo", Support::OwnOnly(NOT_YET)),
    ("hpl", Support::OwnOnly(NOT_YET)),
    ("hpl3", Support::Draws),
    ("idtech", Support::OwnOnly(NOT_YET)),
    ("idtech5", Support::OwnOnly(NOT_YET)),
    ("iw", Support::OwnOnly(NOT_YET)),
    ("java", Support::OwnOnly(NOT_YET)),
    ("kex-dark", Support::OwnOnly(NOT_YET)),
    ("kunos", Support::OwnOnly(NOT_YET)),
    ("lionhead", Support::OwnOnly(NOT_YET)),
    ("lithtech", Support::OwnOnly(NOT_YET)),
    ("maxfx", Support::OwnOnly(NOT_YET)),
    ("mtf", Support::Draws),
    ("naughtydog", Support::OwnOnly(NOT_YET)),
    ("nms", Support::OwnOnly(NOT_YET)),
    ("obscure", Support::OwnOnly(NOT_YET)),
    ("odyssey", Support::OwnOnly(NOT_YET)),
    ("pdb", Support::OwnOnly(NOT_YET)),
    ("prism3d", Support::OwnOnly(NOT_YET)),
    ("rage", Support::OwnOnly(NOT_YET)),
    ("re-engine", Support::OwnOnly(NOT_YET)),
    ("red", Support::OwnOnly(NOT_YET)),
    ("red2", Support::OwnOnly(NOT_YET)),
    ("red3", Support::OwnOnly(NOT_YET)),
    ("renderware", Support::OwnOnly(NOT_YET)),
    ("respawn", Support::OwnOnly(NOT_YET)),
    // SnowRunner's camera path sets the FOV on the camera (native/saber/src/combine/camera_hook.cpp);
    // MudRunner's and RoadCraft's do not.
    ("saber", Support::Games(&["SnowRunner"], NOT_YET)),
    ("source", Support::Draws),
    ("stormworks", Support::Draws),
    ("thekla", Support::OwnOnly(NOT_YET)),
    ("titanium", Support::Draws),
    ("unity", Support::Draws),
    ("unity-il2cpp", Support::Draws),
    ("unreal", Support::Draws),
    ("unreal2", Support::OwnOnly(NOT_YET)),
    ("volition", Support::OwnOnly(NOT_YET)),
];

/// The reason for a backend whose FOV path has not been built and proven in a game yet.
const NOT_YET: &str = "HeadStart cannot change this engine's field of view yet.";

/// What `backend` does with GameFov. An unknown name is a programming error: every backend in
/// native/ is listed.
pub fn support(backend: &str) -> Support {
    BACKENDS
        .iter()
        .find(|(name, _)| *name == backend)
        .map(|(_, s)| *s)
        .unwrap_or_else(|| unreachable!("{backend} is not a backend GameFov knows"))
}

/// The reason for an Unreal Engine 3 game: the unreal backend's UE3 path
/// (native/unreal/src/ue3_view_hook.cpp) moves the view point and reads the game's projection,
/// but sets no FOV.
const UE3_NOT_YET: &str = "HeadStart cannot change an Unreal Engine 3 game's field of view yet.";

/// Why a game on `backend`, identified as `engine` and run with the profile at `profile` (`None`
/// for none), keeps its own FOV; `None` where the backend draws GameFov for it.
pub fn own_only(backend: &str, engine: GameEngine, profile: Option<&Path>) -> Option<&'static str> {
    match support(backend) {
        Support::Draws if engine == GameEngine::UnrealEngine3 => Some(UE3_NOT_YET),
        Support::Draws => None,
        Support::OwnOnly(why) => Some(why),
        Support::Games(games, why) => {
            let stem = profile.and_then(|p| p.file_stem()).and_then(|s| s.to_str());
            if stem.is_some_and(|stem| games.contains(&stem)) { None } else { Some(why) }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn native() -> std::path::PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native")
    }

    /// Each backend folder's manifest name and its folder.
    fn manifests() -> Vec<(String, std::path::PathBuf)> {
        let mut out = Vec::new();
        for entry in std::fs::read_dir(native()).unwrap() {
            let dir = entry.unwrap().path();
            let manifest = dir.join("manifest.toml");
            if !manifest.is_file() {
                continue;
            }
            let doc: toml::Table = toml::from_str(&std::fs::read_to_string(&manifest).unwrap()).unwrap();
            out.push((doc["name"].as_str().unwrap().to_string(), dir));
        }
        out.sort();
        out
    }

    /// The setting shows for exactly the exported games whose profile names the function that draws it.
    #[test]
    fn exported_games_are_the_ones_with_set_fov() {
        let mut with: Vec<String> = Vec::new();
        for entry in std::fs::read_dir(native().join("exported/profiles")).unwrap() {
            let path = entry.unwrap().path();
            let doc: toml::Table = toml::from_str(&std::fs::read_to_string(&path).unwrap()).unwrap();
            if doc["view"].get("set_fov").is_some() {
                with.push(path.file_stem().unwrap().to_string_lossy().into_owned());
            }
        }
        with.sort();
        let Some(Support::Games(games, _)) = BACKENDS.iter().find(|(b, _)| *b == "exported").map(|(_, s)| s) else {
            panic!("exported is not listed by game");
        };
        assert_eq!(with, *games);
    }

    fn sources_mention(dir: &Path, needle: &str) -> bool {
        let mut stack = vec![dir.to_path_buf()];
        while let Some(d) = stack.pop() {
            let Ok(read) = std::fs::read_dir(&d) else { continue };
            for e in read {
                let p = e.unwrap().path();
                if p.is_dir() {
                    stack.push(p);
                } else if matches!(p.extension().and_then(|x| x.to_str()), Some("cpp" | "h" | "cs"))
                    && std::fs::read_to_string(&p).map(|t| t.contains(needle)).unwrap_or(false)
                {
                    return true;
                }
            }
        }
        false
    }

    /// Every .cpp under `dir` that names FovOverride (each declares and constructs its own) also
    /// names the profile's keepGameFov, and at least one does.
    fn every_fov_override_file_hands_keep(dir: &Path) -> bool {
        let mut stack = vec![dir.to_path_buf()];
        let mut found = false;
        while let Some(d) = stack.pop() {
            let Ok(read) = std::fs::read_dir(&d) else { continue };
            for e in read {
                let p = e.unwrap().path();
                if p.is_dir() {
                    stack.push(p);
                } else if p.extension().and_then(|x| x.to_str()) == Some("cpp") {
                    let text = std::fs::read_to_string(&p).unwrap();
                    if text.contains("FovOverride") {
                        if !text.contains("keepGameFov") {
                            return false;
                        }
                        found = true;
                    }
                }
            }
        }
        found
    }

    #[test]
    fn an_unreal_engine_3_game_keeps_its_own_fov_and_an_unreal_4_game_takes_gamefov() {
        assert_eq!(own_only("unreal", GameEngine::UnrealEngine, None), None);
        assert_eq!(own_only("unreal", GameEngine::UnrealEngine3, None), Some(UE3_NOT_YET));
        let ue3 = std::fs::read_to_string(native().join("unreal/src/ue3_view_hook.cpp")).unwrap();
        assert!(!ue3.contains("FovOverride"), "the UE3 path draws GameFov now: drop UE3_NOT_YET");
    }

    #[test]
    fn a_saber_game_takes_gamefov_only_where_its_profile_is_named() {
        let profiles = native().join("saber/profiles");
        let engine = GameEngine::Unknown;
        assert_eq!(own_only("saber", engine, Some(&profiles.join("SnowRunner.toml"))), None);
        assert_eq!(own_only("saber", engine, Some(&profiles.join("MudRunner.toml"))), Some(NOT_YET));
        assert_eq!(own_only("saber", engine, None), Some(NOT_YET));
    }

    #[test]
    fn every_backend_in_native_is_listed_once_in_name_order() {
        let names: Vec<&str> = BACKENDS.iter().map(|(n, _)| *n).collect();
        let mut sorted = names.clone();
        sorted.sort();
        sorted.dedup();
        assert_eq!(names, sorted, "BACKENDS is in name order with no name twice");
        let found: Vec<String> = manifests().into_iter().map(|(n, _)| n).collect();
        assert_eq!(names, found.iter().map(String::as_str).collect::<Vec<_>>());
    }

    #[test]
    fn a_backend_that_draws_steps_a_fov_override_and_one_that_does_not_never_does() {
        for (name, dir) in manifests() {
            // The Unity Mono backend's camera code is managed: its host steps the override there.
            let src = if name == "unity" { native().join("../managed") } else { dir.join("src") };
            let steps = sources_mention(&src, "FovOverride");
            // [view] keep_game_fov is read, and handed to every FovOverride, where GameFov is
            // drawn, and refused by the shared reader everywhere else.
            let (reads_keep, hands_keep) = if name == "unity" {
                (sources_mention(&src, "\"keep_game_fov\""), sources_mention(&src, "new FovOverride(\"the view\", _profile.KeepGameFov)"))
            } else {
                (sources_mention(&src, "DrawsGameFov::Yes"), every_fov_override_file_hands_keep(&src))
            };
            let draws = !matches!(support(&name), Support::OwnOnly(_));
            assert_eq!(reads_keep, draws, "{name}: [view] keep_game_fov is read where GameFov is drawn, and only there");
            if draws {
                assert!(hands_keep, "{name} draws GameFov but hands no FovOverride the profile's keep_game_fov");
            }
            match support(&name) {
                Support::Draws => assert!(steps, "{name} draws GameFov but its source has no FovOverride"),
                Support::Games(games, why) => {
                    assert!(steps, "{name} draws GameFov in {games:?} but its source has no FovOverride");
                    assert!(why.ends_with('.') && !why.is_empty());
                    for game in games {
                        let profile = dir.join("profiles").join(format!("{game}.toml"));
                        assert!(profile.is_file(), "{name} draws GameFov in {game}, which has no {}", profile.display());
                    }
                }
                Support::OwnOnly(why) => {
                    assert!(!steps, "{name} steps a FovOverride but says {why}");
                    assert!(why.ends_with('.') && !why.is_empty());
                }
            }
        }
    }
}
