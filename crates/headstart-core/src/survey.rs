// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What Headstart would make of each installed game, read from its files without running
//! it: the executable a backend would claim, and whether a profile names the game. A
//! running game can say more than its files (the modules it loads, its command line), so
//! this is an estimate of coverage, and every row says what it rests on.

use std::path::{Path, PathBuf};

use serde::Serialize;

use crate::engine::{self, Probe};
use crate::manifest::Backends;
use crate::process;
use crate::profiled::{ProcessFacts, Profiled};
use crate::stores::SteamApp;
use crate::Error;

/// How deep under the install folder executables are looked for: `Game\Binaries\Win64`
/// is three folders down.
const MAX_DEPTH: usize = 4;

/// Executables that ship beside games and are never the game.
const NOT_GAMES: &[&str] = &[
    "*crash*", "unins*", "*redist*", "vc_redist*", "dxsetup*", "dotnet*", "*setup*", "*installer*", "UE4PrereqSetup*",
    "UEPrereqSetup*", "*report*", "*cleanup*", "7z*", "python*", "*server*", "*editor*", "*benchmark*", "cefprocess*",
    "*webhelper*", "*elevate*", "*touchup*", "*update*", "start_protected_game.exe", "EasyAntiCheat*", "BEService*",
    "fxc.exe", "UnrealEd.exe", "*launcher*", "oalinst*",
];

/// Folders of installers and runtimes that ship beside games. Some games still live in one
/// (the Penumbra games run from `redist`), so under one only an executable a backend or a
/// profile names is looked at.
const NOT_GAME_DIRS: &[&str] =
    &["_CommonRedist", "Redist", "Redistributables", "installers", "Support", "DirectX", "DotNet*", "vcredist*", "__Installer", "Manual"];

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "verdict", rename_all = "kebab-case")]
pub enum Verdict {
    /// A backend claims this executable.
    Claimed {
        exe: PathBuf,
        label: String,
        backend: String,
        supported: bool,
        profile: Profiled,
        /// The anti-cheat Headstart found beside it, or one it could not rule out, which keeps
        /// it from being loaded into the game.
        anticheat: Option<String>,
    },
    /// No backend claims any executable; the engine guess for the likeliest one.
    Unclaimed { exe: Option<PathBuf>, engine: String },
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Surveyed {
    pub app: SteamApp,
    pub verdict: Verdict,
    /// Executables that could not be read, and why.
    pub problems: Vec<String>,
}

/// A game on disk has no process to ask: no command line, and no module loaded yet.
struct OnDisk;

impl ProcessFacts for OnDisk {
    fn arguments(&self) -> Result<Vec<String>, Error> {
        Err(Error::Invalid("a game that is not running has no command line to pick its profile by".into()))
    }

    fn module_path(&self, _name: &str) -> Result<Option<PathBuf>, Error> {
        Ok(None)
    }
}

fn named_by_a_backend(backends: &Backends, name: &str) -> bool {
    backends.list.iter().any(|b| {
        b.games.iter().flat_map(|g| &g.exe).chain(b.profiles.iter().flat_map(|p| &p.exes)).any(|e| crate::manifest::glob(e, name))
    })
}

fn executables(backends: &Backends, dir: &Path, depth: usize, in_installers: bool, out: &mut Vec<PathBuf>) {
    let Ok(read) = std::fs::read_dir(dir) else { return };
    for e in read.flatten() {
        let path = e.path();
        let Ok(kind) = e.file_type() else { continue };
        if kind.is_dir() {
            let name = e.file_name().to_string_lossy().into_owned();
            if depth < MAX_DEPTH {
                let installers = in_installers || NOT_GAME_DIRS.iter().any(|p| crate::manifest::glob(p, &name));
                executables(backends, &path, depth + 1, installers, out);
            }
        } else if path.extension().is_some_and(|x| x.eq_ignore_ascii_case("exe")) {
            let name = e.file_name().to_string_lossy().into_owned();
            if !NOT_GAMES.iter().any(|p| crate::manifest::glob(p, &name)) && (!in_installers || named_by_a_backend(backends, &name)) {
                out.push(path);
            }
        }
    }
}

/// Everything `engine::identify` reads about a game, from its files. The DLLs beside the
/// executable stand in for the modules it would load.
fn probe_on_disk(exe: &Path) -> Result<Probe, Error> {
    let mut p = process::probe_file(exe)?;
    p.module_names = p.sibling_names.iter().filter(|n| n.to_ascii_lowercase().ends_with(".dll")).cloned().collect();
    Ok(p)
}

fn rank(v: &Verdict, size: u64) -> (u8, u64) {
    let tier = match v {
        Verdict::Claimed { profile: Profiled::Named { .. }, supported: true, .. } => 4,
        Verdict::Claimed { supported: true, .. } => 3,
        Verdict::Claimed { .. } => 2,
        Verdict::Unclaimed { engine, .. } if engine != engine::label(engine::GameEngine::Unknown) => 1,
        Verdict::Unclaimed { .. } => 0,
    };
    (tier, size)
}

/// What Headstart would make of one installed game: of all its executables, the one a backend
/// would most likely run in (one a profile names, then one a backend claims, then the
/// biggest), and what Headstart says about it.
pub fn survey_app(backends: &Backends, app: &SteamApp) -> Surveyed {
    let mut exes = Vec::new();
    executables(backends, &app.dir, 0, false, &mut exes);
    let mut problems = Vec::new();
    let mut best: Option<((u8, u64), Verdict)> = None;
    for exe in exes {
        let size = std::fs::metadata(&exe).map(|m| m.len()).unwrap_or(0);
        let probe = match probe_on_disk(&exe) {
            Ok(p) => p,
            Err(e) => {
                problems.push(format!("{}: {e}", exe.display()));
                continue;
            }
        };
        let id = match backends.identify(&probe, &OnDisk) {
            Ok(id) => id,
            Err(e) => {
                problems.push(format!("{}: {e}", exe.display()));
                continue;
            }
        };
        let verdict = match id.info.profile {
            Some(profile) => Verdict::Claimed {
                exe: exe.clone(),
                label: id.info.label,
                backend: id.info.backend,
                supported: id.info.supported,
                profile,
                anticheat: engine::anticheat(&probe).map(str::to_string).or_else(|| {
                    probe.anticheat_read_error.as_ref().map(|e| format!("anti-cheat HeadStart could not rule out ({e})"))
                }),
            },
            None => Verdict::Unclaimed { exe: Some(exe.clone()), engine: id.info.label },
        };
        let r = rank(&verdict, size);
        if best.as_ref().is_none_or(|(b, _)| r > *b) {
            best = Some((r, verdict));
        }
    }
    let verdict = best
        .map(|(_, v)| v)
        .unwrap_or_else(|| Verdict::Unclaimed { exe: None, engine: engine::label(engine::GameEngine::Unknown).to_string() });
    Surveyed { app: app.clone(), verdict, problems }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn leaves_out_what_ships_beside_games() {
        for n in ["UnityCrashHandler64.exe", "unins000.exe", "VC_redist.x64.exe", "UE4PrereqSetup_x64.exe", "CrashReportClient.exe", "oalinst.exe"] {
            assert!(NOT_GAMES.iter().any(|p| crate::manifest::glob(p, n)), "{n}");
        }
        for n in ["_CommonRedist", "Redistributables", "installers"] {
            assert!(NOT_GAME_DIRS.iter().any(|p| crate::manifest::glob(p, n)), "{n}");
        }
        for n in ["FSD-Win64-Shipping.exe", "Subnautica.exe", "hl2.exe"] {
            assert!(!NOT_GAMES.iter().any(|p| crate::manifest::glob(p, n)), "{n}");
        }
    }

    #[test]
    fn a_named_profile_outranks_a_bigger_untested_executable() {
        let claimed = |profile| Verdict::Claimed {
            exe: PathBuf::new(),
            label: String::new(),
            backend: String::new(),
            supported: true,
            profile,
            anticheat: None,
        };
        assert!(rank(&claimed(Profiled::Named { game: "G".into(), path: std::path::PathBuf::new(), refused_anticheat: None, manual_anticheat: None, starts_without_anticheat: false, seated: false, prerelease: None, online_warning: None }), 1) > rank(&claimed(Profiled::Untested), 1 << 30));
        assert!(rank(&claimed(Profiled::Untested), 1) > rank(&Verdict::Unclaimed { exe: None, engine: "REDengine".into() }, 1 << 30));
        let unknown = Verdict::Unclaimed { exe: None, engine: engine::label(engine::GameEngine::Unknown).into() };
        assert!(rank(&Verdict::Unclaimed { exe: None, engine: "REDengine".into() }, 1) > rank(&unknown, 1 << 30));
    }

    // Copies the test executable in as the game's, which is a PE image only on Windows.
    #[cfg(windows)]
    #[test]
    fn surveys_an_install_from_its_files() {
        let root = std::env::temp_dir().join(format!("headstart-survey-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let bin = root.join("Abzu").join("Binaries").join("Win64");
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::create_dir_all(root.join("Abzu").join("Content").join("Paks")).unwrap();
        let this = std::env::current_exe().unwrap();
        std::fs::copy(&this, bin.join("Abzu-Win64-Shipping.exe")).unwrap();
        std::fs::copy(&this, root.join("UnityCrashHandler64.exe")).unwrap();
        let text = "name = \"unreal\"\nlabel = \"Unreal\"\ndll = \"u.dll\"\n[[game]]\ndetector = \"unreal-engine\"\n";
        let backends = Backends { list: vec![crate::manifest::parse("unreal", Path::new(r"C:\b\unreal\manifest.toml"), text).unwrap()] };
        let s = survey_app(&backends, &SteamApp { id: 1, name: "ABZU".into(), dir: root.clone() });
        std::fs::remove_dir_all(&root).unwrap();
        match s.verdict {
            Verdict::Claimed { exe, profile, supported, .. } => {
                assert_eq!(exe.file_name().unwrap(), "Abzu-Win64-Shipping.exe");
                assert_eq!(profile, Profiled::Untested);
                assert!(supported);
            }
            other => panic!("{other:?}"),
        }
        assert!(s.problems.is_empty(), "{:?}", s.problems);
    }

    // Copies the test executable in as the game's, which is a PE image only on Windows.
    #[cfg(windows)]
    #[test]
    fn finds_a_named_game_in_a_redist_folder_and_no_installer_beside_it() {
        let root = std::env::temp_dir().join(format!("headstart-survey-redist-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let redist = root.join("redist");
        std::fs::create_dir_all(redist.join("maps")).unwrap();
        std::fs::write(redist.join("maps").join("level01_cells.hps"), "").unwrap();
        let this = std::env::current_exe().unwrap();
        std::fs::copy(&this, redist.join("Penumbra.exe")).unwrap();
        std::fs::copy(&this, redist.join("super_secret.exe")).unwrap();
        std::fs::copy(&this, root.join("oalinst.exe")).unwrap();
        let text = "name = \"hpl\"\nlabel = \"HPL\"\ndll_x86 = \"h.dll\"\n[[game]]\nlabel = \"Penumbra: Black Plague\"\nexe = [\"penumbra.exe\"]\nfiles = [\"maps/level01_cells.hps\"]\n";
        let backends = Backends { list: vec![crate::manifest::parse("hpl", Path::new(r"C:\b\hpl\manifest.toml"), text).unwrap()] };
        let mut found = Vec::new();
        executables(&backends, &root, 0, false, &mut found);
        let s = survey_app(&backends, &SteamApp { id: 1, name: "Penumbra: Black Plague".into(), dir: root.clone() });
        std::fs::remove_dir_all(&root).unwrap();
        assert_eq!(found, vec![redist.join("Penumbra.exe")]);
        match s.verdict {
            Verdict::Claimed { exe, label, .. } => {
                assert_eq!(exe.file_name().unwrap(), "Penumbra.exe");
                assert_eq!(label, "Penumbra: Black Plague");
            }
            other => panic!("{other:?}"),
        }
    }
}
