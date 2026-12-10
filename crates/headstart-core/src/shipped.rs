// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! For the tests: the profiles Headstart ships, from this checkout's `native/` and from the
//! private headstart-prerelease checkout, which holds every pre-release game's profile and
//! `[[game]]` tables in the same layout (`native/<backend>/profiles/*.toml`,
//! `native/<backend>/manifest.prerelease.toml`). scripts/prerelease.mjs finds it the same way
//! for the debug build.

use std::path::{Path, PathBuf};
use std::sync::OnceLock;

use crate::catalog::PROFILES_DIR;

/// This checkout's root.
pub(crate) fn repo() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")
}

/// headstart-prerelease's `native/`, which may not exist yet unless HEADSTART_PRERELEASE names it. The repository sits beside the
/// main checkout, which a worktree under `.lab/` shares its git folder with. CI, which cannot
/// fetch the private repository, goes without it where it is missing, and a run that sets
/// HEADSTART_NO_PRERELEASE goes without it always: then only this checkout's games are checked.
/// HEADSTART_PRERELEASE names another checkout of it to use instead, as native/common/prerelease.cmake reads it.
pub(crate) fn prerelease_native() -> Option<&'static Path> {
    static FOUND: OnceLock<Option<PathBuf>> = OnceLock::new();
    FOUND
        .get_or_init(|| {
            if std::env::var_os("HEADSTART_NO_PRERELEASE").is_some() {
                return None;
            }
            if let Some(named) = std::env::var_os("HEADSTART_PRERELEASE") {
                let native = PathBuf::from(&named).join("native");
                assert!(
                    Path::new(&named).is_absolute() && native.is_dir(),
                    "HEADSTART_PRERELEASE must be the absolute path of a headstart-prerelease checkout, and {:?} has no native folder",
                    named
                );
                return Some(native);
            }
            let out = std::process::Command::new("git")
                .args(["rev-parse", "--path-format=absolute", "--git-common-dir"])
                .current_dir(repo())
                .output()
                .expect("git runs");
            assert!(out.status.success(), "git rev-parse --git-common-dir: {}", String::from_utf8_lossy(&out.stderr));
            let common = PathBuf::from(String::from_utf8(out.stdout).unwrap().trim());
            let dir = common.parent().and_then(Path::parent).expect("the git folder is inside a checkout").join("headstart-prerelease");
            if dir.join(".git").exists() {
                Some(dir.join("native"))
            } else if std::env::var_os("CI").is_some() {
                None
            } else {
                panic!(
                    "the pre-release games' repository is missing: clone itsloopyo/headstart-prerelease to {}, or set HEADSTART_NO_PRERELEASE=1 to build without them",
                    dir.display()
                )
            }
        })
        .as_deref()
}

/// Every `native/` folder that holds backends: this checkout's, then headstart-prerelease's.
pub(crate) fn natives() -> Vec<PathBuf> {
    let mut out = vec![repo().join("native")];
    out.extend(prerelease_native().filter(|n| n.is_dir()).map(Path::to_path_buf));
    out
}

/// Every backend folder of `native` (folder name, path), in name order.
pub(crate) fn backend_folders(native: &Path) -> Vec<(String, PathBuf)> {
    let mut out: Vec<(String, PathBuf)> = std::fs::read_dir(native)
        .unwrap_or_else(|e| panic!("{}: {e}", native.display()))
        .map(|e| e.unwrap())
        .filter(|e| e.file_type().unwrap().is_dir())
        .map(|e| (e.file_name().to_string_lossy().into_owned(), e.path()))
        .collect();
    out.sort();
    out
}

fn is_toml(path: &Path) -> bool {
    path.extension().is_some_and(|x| x.eq_ignore_ascii_case("toml"))
}

/// The profiles in a backend folder's `profiles/`, none when it has no such folder.
fn profile_files(backend_dir: &Path) -> Vec<PathBuf> {
    let Ok(files) = std::fs::read_dir(backend_dir.join(PROFILES_DIR)) else { return Vec::new() };
    files.map(|f| f.unwrap().path()).filter(|p| is_toml(p)).collect()
}

/// Every shipped profile, as (backend folder, file name, path).
pub(crate) fn profiles() -> Vec<(String, String, PathBuf)> {
    let mut out = Vec::new();
    for native in natives() {
        for (backend, dir) in backend_folders(&native) {
            for path in profile_files(&dir) {
                out.push((backend.clone(), path.file_name().unwrap().to_string_lossy().into_owned(), path));
            }
        }
    }
    out
}

/// The `profiles/` folders of one backend folder that exist, this checkout's first.
#[cfg(windows)]
pub(crate) fn profile_dirs(backend: &str) -> Vec<PathBuf> {
    natives().into_iter().map(|n| n.join(backend).join(PROFILES_DIR)).filter(|d| d.is_dir()).collect()
}

fn is_prerelease(path: &Path) -> bool {
    let doc: toml::Table = toml::from_str(&std::fs::read_to_string(path).unwrap()).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
    doc.get("game").and_then(|g| g.get("prerelease")).is_some()
}

/// Pre-release games are kept out of this repository (owner, 2026-11-24), and a rebase over
/// an old branch can bring one back.
#[test]
fn no_pre_release_game_is_kept_in_this_repository() {
    let mut problems = Vec::new();
    for (backend, dir) in backend_folders(&repo().join("native")) {
        for path in profile_files(&dir).into_iter().filter(|p| is_prerelease(p)) {
            problems.push(format!(
                "native/{backend}/profiles/{} is pre-release: move it to headstart-prerelease's native/{backend}/profiles/, \
                 and the [[game]] table that claims its game to native/{backend}/{} there",
                path.file_name().unwrap().to_string_lossy(),
                crate::manifest::PRERELEASE_GAMES_NAME
            ));
        }
        if dir.join(crate::manifest::PRERELEASE_GAMES_NAME).exists() {
            problems.push(format!("native/{backend}/{} belongs in headstart-prerelease", crate::manifest::PRERELEASE_GAMES_NAME));
        }
    }
    assert!(problems.is_empty(), "{}", problems.join("\n"));
}

#[cfg(test)]
const TESTS_DIR: &str = "tests";

#[test]
fn headstart_prerelease_holds_only_pre_release_games_of_headstart_s_backends() {
    let Some(private) = prerelease_native().filter(|n| n.is_dir()) else { return };
    let public = repo().join("native");
    let mut problems = Vec::new();
    for (backend, dir) in backend_folders(private) {
        if !public.join(&backend).join(crate::manifest::MANIFEST_NAME).is_file() {
            problems.push(format!("headstart-prerelease's native/{backend} is no backend of HeadStart's (native/{backend}/manifest.toml)"));
        }
        for e in std::fs::read_dir(&dir).unwrap() {
            let name = e.unwrap().file_name().to_string_lossy().into_owned();
            if !(name == PROFILES_DIR || name == TESTS_DIR || name == crate::manifest::PRERELEASE_GAMES_NAME) {
                problems.push(format!(
                    "headstart-prerelease's native/{backend}/{name}: a backend folder there holds only profiles/, tests/ and {}",
                    crate::manifest::PRERELEASE_GAMES_NAME
                ));
            }
        }
        // Each <stem>.prerelease.inc there is included by native/<backend>/tests/<stem>.cpp or .h here.
        if let Ok(tests) = std::fs::read_dir(dir.join(TESTS_DIR)) {
            for t in tests {
                let name = t.unwrap().file_name().to_string_lossy().into_owned();
                let here = name.strip_suffix(".prerelease.inc").filter(|stem| {
                    ["cpp", "h"].iter().any(|x| {
                        std::fs::read_to_string(public.join(&backend).join(TESTS_DIR).join(format!("{stem}.{x}")))
                            .is_ok_and(|text| text.contains(&format!("#include \"{name}\"")))
                    })
                });
                if here.is_none() {
                    problems.push(format!(
                        "headstart-prerelease's native/{backend}/tests/{name} is no <stem>.prerelease.inc that native/{backend}/tests/<stem>.cpp or .h includes"
                    ));
                }
            }
        }
        let Ok(files) = std::fs::read_dir(dir.join(PROFILES_DIR)) else { continue };
        for f in files {
            let path = f.unwrap().path();
            let name = path.file_name().unwrap().to_string_lossy().into_owned();
            if !is_toml(&path) {
                problems.push(format!("headstart-prerelease's native/{backend}/profiles/{name} is not a profile"));
                continue;
            }
            if !is_prerelease(&path) {
                problems.push(format!(
                    "headstart-prerelease's native/{backend}/profiles/{name} is no longer pre-release: move it to native/{backend}/profiles/ \
                     here, with its [[game]] table from manifest.prerelease.toml into native/{backend}/manifest.toml"
                ));
            }
            if public.join(&backend).join(PROFILES_DIR).join(&name).exists() {
                problems.push(format!("native/{backend}/profiles/{name} is in both checkouts; keep one"));
            }
        }
    }
    assert!(problems.is_empty(), "{}", problems.join("\n"));
}
