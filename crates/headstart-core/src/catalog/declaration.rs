// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a profile declares in words in `[game] crosshair`, `[game] culling` and `[game] weapon`, and the check
//! that a reason given there (or in `[absent]`) is about the game, not about Headstart.

/// What a profile with no `[reticle]` says of the game's crosshair in `[game] crosshair`.
/// A game with a crosshair that head tracking leaves at screen centre is the fault the
/// owner reports most (Trepang2 and Ethan Carter shipped so in 2026-11), so every shipped
/// profile settles it: a `[reticle]` section, the Unreal and HPL3 backends' `[absent]
/// crosshair`, or this key.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum CrosshairDeclaration<'a> {
    /// `"none: <reason>"`: the game draws no crosshair; the reason says what it has
    /// instead (a racing game's car, a god game's hand).
    None(&'a str),
    /// `"backend: <source file>: <how>"`: the backend moves this game's crosshair in its
    /// own code, from sections of its own; the file is where, from the repo root.
    Backend { file: &'a str, how: &'a str },
}

/// What in a reason (a `[game] crosshair` "none:" reason or "backend:" how, an `[absent]
/// crosshair` or `[absent] ads` reason, or any `[game] culling` or `[game] weapon` text) puts a fault down to Headstart rather than
/// to the game. A crosshair the backend cannot yet move, or a cull the pose does not yet
/// reach, is backend work, never a reason to leave the fault in. Thief's profile left its
/// crosshair at centre into 2026-11 with a comment saying "the backend moves GFx
/// crosshairs only in x86 games", and the owner reported it; a reason worded like that is
/// refused here, while comments are only caught by review.
/// The phrase found, or None for a reason about the game itself.
pub fn headstart_excuse(reason: &str) -> Option<&'static str> {
    let text = reason.to_lowercase().replace('\u{2019}', "'");
    // A state of the work.
    const UNFINISHED: &[&str] =
        &["not yet", "yet to", "for now", "not implemented", "unimplemented", "not supported", "unsupported", "todo"];
    // An architecture, an excuse in a clause that limits what works to it or says something cannot.
    const ARCHITECTURE: &[&str] = &["x86", "x64", "32-bit", "64-bit", "32bit", "64bit"];
    // A cannot is an excuse in a clause that names us, not only the game or its player.
    const OURS: &[&str] = &["backend", "backend's", "headstart", "headstart's", "mod", "mod's", "we", "our"];
    const CANNOT: &[&str] = &[
        "can't", "cannot", "can not", "unable", "not able", "does not", "doesn't", "has no way", "lacks", "won't",
        "will not", "never", "isn't", "is not",
    ];
    if let Some(found) = UNFINISHED.iter().find(|p| text.contains(*p)) {
        return Some(found);
    }
    // "reads no aim state yet": a yet anywhere is work left.
    if text.split(|c: char| !c.is_alphanumeric()).any(|w| w == "yet") {
        return Some("yet");
    }
    for clause in text.split([';', ',', '.', '(', ')', ':']) {
        let words: Vec<&str> =
            clause.split(|c: char| !(c.is_alphanumeric() || c == '-' || c == '\'')).filter(|w| !w.is_empty()).collect();
        let has = |w: &str| words.contains(&w);
        let pair = |a: &str, b: &str| words.windows(2).any(|p| p[0] == a && p[1] == b);
        let cannot = CANNOT.iter().find(|p| clause.contains(*p)).copied();
        let arch = ARCHITECTURE.iter().find(|a| has(a)).copied().or_else(|| {
            if pair("32", "bit") {
                Some("32 bit")
            } else if pair("64", "bit") {
                Some("64 bit")
            } else {
                None
            }
        });
        if let Some(arch) = arch {
            if cannot.is_some() || has("only") {
                return Some(arch);
            }
        }
        if cannot.is_some() && (OURS.iter().any(|o| has(o)) || clause.contains("head tracking")) {
            return cannot;
        }
    }
    None
}

pub(super) fn excuse_error(excuse: &str) -> String {
    format!(
        "blames HeadStart (\"{excuse}\"): a crosshair the backend cannot move yet, or moves only on another architecture, \
         is backend work, not a reason; move it with [reticle] or backend code"
    )
}

/// The source file and the how of a `"backend: <source file>: <how>"` declaration, from what
/// follows `backend:`. None when either is missing or the file has white space in it.
fn backend_citation(rest: &str) -> Option<(&str, &str)> {
    let (file, how) = rest.split_once(':')?;
    let (file, how) = (file.trim(), how.trim());
    (!file.is_empty() && !how.is_empty() && !file.contains(char::is_whitespace)).then_some((file, how))
}

/// Reads a `[game] crosshair` value.
pub fn parse_crosshair(value: &str) -> Result<CrosshairDeclaration<'_>, String> {
    let need = "[game] crosshair must be \"none: <why the game has no crosshair>\" or \"backend: <source file>: <how the backend moves it>\"";
    if let Some(why) = value.strip_prefix("none:") {
        let why = why.trim();
        if why.is_empty() {
            return Err(need.into());
        }
        if let Some(excuse) = headstart_excuse(why) {
            return Err(format!("[game] crosshair {}", excuse_error(excuse)));
        }
        return Ok(CrosshairDeclaration::None(why));
    }
    if let Some(rest) = value.strip_prefix("backend:") {
        let (file, how) = backend_citation(rest).ok_or_else(|| need.to_string())?;
        if let Some(excuse) = headstart_excuse(how) {
            return Err(format!("[game] crosshair {}", excuse_error(excuse)));
        }
        return Ok(CrosshairDeclaration::Backend { file, how });
    }
    Err(need.into())
}

/// What a profile says in `[game] culling` of how nothing the head turns to is culled.
/// Engines cull, pick LODs and stream from the camera they were handed, so a pose applied
/// after that leaves holes and pop-in towards the turn. Kingdom Come II, Wobbly Life,
/// Burnout Paradise and No Man's Sky all shipped so (owner, 2026-11-07), so every shipped
/// profile answers it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum CullingDeclaration<'a> {
    /// `"backend: <source file>: <how>"`: the code that puts the pose where the game decides
    /// visibility, or hands that decision the drawn view; the file is where, from the repo root.
    Backend { file: &'a str, how: &'a str },
    /// `"proven: <evidence>"`: captures at head yaw +60 and -60 and pitch +45 beside the same
    /// views turned by the mouse, with nothing missing. The evidence names them and the angles.
    Proven(&'a str),
    /// `"unproven: <what is known>"`: nobody has captured it; the lead queues a check from these.
    /// Only the profiles the culling sweep of 2026-11-08 left open may say it (the test's
    /// CULLING_UNPROVEN).
    Unproven(&'a str),
}

/// Reads a `[game] culling` value.
pub fn parse_culling(value: &str) -> Result<CullingDeclaration<'_>, String> {
    let need = "[game] culling must be \"backend: <source file>: <how the pose reaches what decides visibility>\", \
                \"proven: <captures at head yaw +-60 and pitch +45>\" or \"unproven: <what is known>\"";
    let blames = |text: &str| {
        headstart_excuse(text).map(|excuse| {
            format!(
                "[game] culling blames HeadStart (\"{excuse}\"): a cull the head pose does not reach is backend work, \
                 not a reason; say what the game does"
            )
        })
    };
    let declaration = if let Some(rest) = value.strip_prefix("backend:") {
        let (file, how) = backend_citation(rest).ok_or_else(|| need.to_string())?;
        CullingDeclaration::Backend { file, how }
    } else if let Some(evidence) = value.strip_prefix("proven:") {
        let evidence = evidence.trim();
        let lower = evidence.to_lowercase();
        if !["yaw", "pitch", "60", "45"].iter().all(|w| lower.contains(w)) {
            return Err("[game] culling proven: must name the captures and the head yaw 60 and pitch 45 they were taken at".into());
        }
        CullingDeclaration::Proven(evidence)
    } else if let Some(known) = value.strip_prefix("unproven:") {
        let known = known.trim();
        if known.is_empty() {
            return Err(need.into());
        }
        CullingDeclaration::Unproven(known)
    } else {
        return Err(need.into());
    };
    let text = match declaration {
        CullingDeclaration::Backend { how, .. } => how,
        CullingDeclaration::Proven(t) | CullingDeclaration::Unproven(t) => t,
    };
    match blames(text) {
        Some(e) => Err(e),
        None => Ok(declaration),
    }
}

/// What a profile says in `[game] weapon` of how the held gun and arms are drawn. The owner's
/// rule (2026-12-01): they slide across the screen exactly as the world does when the head
/// turns, at the hip and down the sights, at every screen shape. A game that draws the gun
/// through a projection of its own FOV turns it further or less far than the world unless the
/// backend corrects it by the ratio of the two; BioShock, BioShock 2 Remastered and Blue Estate
/// shipped with the gun drifting, unseen because nothing made a profile say how its gun is drawn.
/// A `[weapon]` or `[weapon_pass]` section is the backend's correction and settles it too.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum WeaponDeclaration<'a> {
    /// `"none: <why>"`: no held gun or arms are in view (third person, a car, no weapon).
    None(&'a str),
    /// `"world: <evidence>"`: the gun is drawn through the world's own projection; the evidence
    /// is the code read (file:line) or a measured run.
    World(&'a str),
    /// `"backend: <source file>: <how>"`: the backend corrects the gun in its own code; the file
    /// is where, from the repo root.
    Backend { file: &'a str, how: &'a str },
}

/// Reads a `[game] weapon` value.
pub fn parse_weapon(value: &str) -> Result<WeaponDeclaration<'_>, String> {
    let need = "[game] weapon must be \"none: <why no held gun or arms are in view>\", \
                \"world: <evidence the gun is drawn with the world's projection>\" or \
                \"backend: <source file>: <how the backend corrects the gun>\"";
    let declaration = if let Some(why) = value.strip_prefix("none:") {
        WeaponDeclaration::None(why.trim())
    } else if let Some(evidence) = value.strip_prefix("world:") {
        WeaponDeclaration::World(evidence.trim())
    } else if let Some(rest) = value.strip_prefix("backend:") {
        let (file, how) = backend_citation(rest).ok_or_else(|| need.to_string())?;
        WeaponDeclaration::Backend { file, how }
    } else {
        return Err(need.into());
    };
    let text = match declaration {
        WeaponDeclaration::None(t) | WeaponDeclaration::World(t) => t,
        WeaponDeclaration::Backend { how, .. } => how,
    };
    if text.is_empty() {
        return Err(need.into());
    }
    if let Some(excuse) = headstart_excuse(text) {
        return Err(format!(
            "[game] weapon blames HeadStart (\"{excuse}\"): a gun the backend does not correct is backend work, not a reason; \
             say what the game does, or correct the gun in the backend"
        ));
    }
    Ok(declaration)
}

/// What a profile says in `[game] local_players` of the players on one PC. Every player on the
/// PC gets a view of their own for their head to move (owner, 2026-10-07, the fleet's Address
/// multiplayer prompt): in the game's own split screen, a tracker for each pane; where the
/// players share one camera, a split screen Headstart builds. Horizon Chase Turbo's players two
/// to four were found untracked in game by the owner (2026-12-03), so every shipped profile
/// answers it and the catalog's test holds each answer to the profile and its backend.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum LocalPlayersDeclaration<'a> {
    /// `"one: <evidence>"`: the game puts one player on a PC; any other player is on a PC of
    /// their own, running their own Headstart.
    One(&'a str),
    /// `"split: <evidence>"`: the game draws a pane of its own for each player on the PC.
    Split(&'a str),
    /// `"shared: <evidence>"`: the players on the PC share one camera.
    Shared(&'a str),
    /// `"unseen: <what is known>"`: the game seats more than one player on a PC, and how it
    /// draws them was not seen.
    Unseen(&'a str),
}

/// Reads a `[game] local_players` value.
pub fn parse_local_players(value: &str) -> Result<LocalPlayersDeclaration<'_>, String> {
    let need = "[game] local_players must be \"one: <evidence the game puts one player on a PC>\", \
                \"split: <evidence the game draws a pane for each player on the PC>\", \
                \"shared: <evidence the players on the PC share one camera>\" or \"unseen: <what is known>\"";
    let (kind, text) = value.split_once(':').ok_or_else(|| need.to_string())?;
    let text = text.trim();
    if text.is_empty() {
        return Err(need.into());
    }
    match kind {
        "one" => Ok(LocalPlayersDeclaration::One(text)),
        "split" => Ok(LocalPlayersDeclaration::Split(text)),
        "shared" => Ok(LocalPlayersDeclaration::Shared(text)),
        "unseen" => Ok(LocalPlayersDeclaration::Unseen(text)),
        _ => Err(need.into()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::{culling_declared, parse_profile};

    #[test]
    fn reads_a_local_players_declaration() {
        assert_eq!(parse_local_players("one: single player"), Ok(LocalPlayersDeclaration::One("single player")));
        assert_eq!(parse_local_players("split: a pane each"), Ok(LocalPlayersDeclaration::Split("a pane each")));
        assert_eq!(parse_local_players("shared:one camera"), Ok(LocalPlayersDeclaration::Shared("one camera")));
        assert_eq!(parse_local_players("unseen: two seats"), Ok(LocalPlayersDeclaration::Unseen("two seats")));
        for bad in ["", "one", "one:", "one:   ", "split screen: yes", "Split: a pane each", "none: alone"] {
            assert!(parse_local_players(bad).unwrap_err().contains("[game] local_players must be"), "{bad}");
        }
        let head = "[game]\nname = \"X\"\n";
        assert!(parse_profile("x.toml", &format!("{head}local_players = \"one: alone\"\n")).is_ok());
        let err = parse_profile("x.toml", &format!("{head}local_players = \"two\"\n")).unwrap_err();
        assert!(err.starts_with("x.toml: [game] local_players must be"), "{err}");
    }

    #[test]
    fn reads_a_culling_declaration() {
        assert_eq!(
            parse_culling("backend: native/criterion/src/cull.cpp: the main view's frustum record is moved onto the drawn view"),
            Ok(CullingDeclaration::Backend {
                file: "native/criterion/src/cull.cpp",
                how: "the main view's frustum record is moved onto the drawn view"
            })
        );
        assert_eq!(
            parse_culling("proven: run kcd2-20261106-121433: head yaw +60 and -60, pitch +45, nothing missing"),
            Ok(CullingDeclaration::Proven("run kcd2-20261106-121433: head yaw +60 and -60, pitch +45, nothing missing"))
        );
        assert_eq!(
            parse_culling("unproven: the pose goes on after the engine culls"),
            Ok(CullingDeclaration::Unproven("the pose goes on after the engine culls"))
        );
        for bad in [
            "unproven:",
            "unproven:  ",
            "backend: x.cpp",
            "backend: : how",
            "backend: a b.cpp: how",
            "proven: looked fine",
            "proven: head yaw 60",
            "proven: head yaw 30 and pitch 20",
            "none",
            "Unproven: x",
        ] {
            assert!(parse_culling(bad).is_err(), "{bad}");
        }
        let head = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        assert!(parse_profile("x.toml", &format!("{head}culling = \"unproven: nobody has looked\"\n")).is_ok());
        let err = parse_profile("x.toml", &format!("{head}culling = \"fine\"\n")).unwrap_err();
        assert!(err.starts_with("x.toml: [game] culling must be"), "{err}");
        assert_eq!(culling_declared(head), Ok(None));
    }

    #[test]
    fn a_culling_reason_that_blames_headstart_is_refused() {
        for excuse in [
            "unproven: not yet checked",
            "unproven: the backend cannot reach the occlusion pass",
            "unproven: HeadStart doesn't pose the cull camera",
            "unproven: culling is left to the game for now",
            "backend: native/unreal/src/view_hook.cpp: posed before the cull; the occlusion pass is unimplemented",
            "proven: run x: head yaw 60 and pitch 45, the backend never widens the cull",
        ] {
            let err = parse_culling(excuse).unwrap_err();
            assert!(err.contains("blames HeadStart"), "{excuse}: {err}");
        }
        for fact in [
            "unproven: the engine culls in CRenderer::Cull before the view hook poses the camera",
            "unproven: the game does not cull by occlusion as far as its code shows",
            "backend: native/java/src/backend.cpp: the pose goes in inside Camera.update, before the frustum is built",
        ] {
            assert!(parse_culling(fact).is_ok(), "{fact}");
        }
    }

    #[test]
    fn reads_a_weapon_declaration() {
        assert_eq!(parse_weapon("none: a racing game; nothing is held"), Ok(WeaponDeclaration::None("a racing game; nothing is held")));
        assert_eq!(
            parse_weapon("world: native/x/src/view.cpp:12 draws the gun through the main view"),
            Ok(WeaponDeclaration::World("native/x/src/view.cpp:12 draws the gun through the main view"))
        );
        assert_eq!(
            parse_weapon("backend: native/source/src/view_hook.cpp: the view model is turned by the ratio of the two FOVs"),
            Ok(WeaponDeclaration::Backend {
                file: "native/source/src/view_hook.cpp",
                how: "the view model is turned by the ratio of the two FOVs"
            })
        );
        for bad in ["none:", "none:  ", "world:", "world: ", "backend: x.cpp", "backend: : how", "backend: a b.cpp: how", "drifts", "None: x"] {
            assert!(parse_weapon(bad).unwrap_err().contains("[game] weapon must be"), "{bad}");
        }
        for excuse in [
            "none: the backend does not correct the gun yet",
            "world: not yet measured",
            "backend: native/unreal/src/foreground_hook.cpp: turned in x64 builds only",
            "none: HeadStart cannot find the view model",
        ] {
            assert!(parse_weapon(excuse).unwrap_err().contains("[game] weapon blames HeadStart"), "{excuse}");
        }
    }

    #[test]
    fn reads_a_crosshair_declaration() {
        assert_eq!(parse_crosshair("none: a car has no crosshair"), Ok(CrosshairDeclaration::None("a car has no crosshair")));
        assert_eq!(
            parse_crosshair("backend: native/red/src/crosshair.cpp: moves the crosshair widget"),
            Ok(CrosshairDeclaration::Backend { file: "native/red/src/crosshair.cpp", how: "moves the crosshair widget" })
        );
        for bad in ["none:", "none:  ", "backend: x.cpp", "backend: : how", "backend: a b.cpp: how", "absent", "None: x"] {
            assert!(parse_crosshair(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn a_crosshair_reason_that_blames_headstart_is_refused() {
        for excuse in [
            "none: the backend moves GFx crosshairs only in x86 games",
            "none: the crosshair stays at centre for now",
            "none: HeadStart cannot move this game's Scaleform crosshair",
            "none: the backend doesn't reach the HUD movie",
            "none: the crosshair cannot be moved by the backend",
            "none: the backend never moves it",
            "none: the mod's hook isn't reached",
            "none: we cannot find it",
            "none: not yet supported on 64-bit builds",
            "none: the backend can\u{2019}t find the widget",
            "backend: native/unreal/src/ue3_view_hook.cpp: moved in 32-bit builds; the x64 build is unimplemented",
        ] {
            let err = parse_crosshair(excuse).unwrap_err();
            assert!(err.contains("blames HeadStart"), "{excuse}: {err}");
        }
        for fact in [
            "none: a racing game; nothing is aimed",
            "none: ObsCure draws no crosshair; the backend's own aim marker shows where the look lands (native/obscure/src/backend.cpp)",
            "none: the goose grabs by the reach of its beak; the game has no crosshair",
            "none: the player cannot aim anything in this game",
            "backend: native/source/src/reticle.cpp: CHudCrosshair is detoured in client.dll in every Source game",
            "none: the game does not draw one (not seen with head tracking on)",
            "none: the game never shows one",
            "backend: native/unreal/src/x.cpp: the call at 0x86A0 is detoured",
            "backend: native/unreal/src/ue3_view_hook.cpp: moved through its script in x86 and x64 builds",
        ] {
            assert!(parse_crosshair(fact).is_ok(), "{fact}");
        }
        let head = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        let err = parse_profile("x.toml", &format!("{head}[absent]\ncrosshair = \"the backend moves it on x86 only\"\n"))
            .unwrap_err();
        assert!(err.contains("[absent] crosshair blames HeadStart"), "{err}");
        assert!(parse_profile("x.toml", &format!("{head}[absent]\ncrosshair = \"a pinball table has no crosshair\"\n")).is_ok());
    }
}
