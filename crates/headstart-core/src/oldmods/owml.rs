// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Our Outer Wilds mod, which Outer Wilds Mod Manager (OWMM) puts in OWML's Mods folder in the
//! roaming app data rather than beside the game. OWML loads every mod whose manifest.json it
//! finds anywhere under Mods, unless the mod's config.json, or default-config.json where there is
//! none, says `"enabled": false` (ow-mods/owml src/OWML.ModLoader/ModFinder.cs GetMods,
//! ModData.cs Enabled). OWMM's own uninstall deletes the mod's folder; this takes out the files
//! in it that are shown to be ours, and the folder with them once it is empty.

use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use super::disk::{io, key, kind_of, walk, within, Kind};
use super::plan::{carries_mark, distinct_name, is_binary, Found, Left, Step};
use super::records::receipts;
use super::table::{Mod, Owml, Table};
use crate::Error;

/// A JSON file, or `None` when it is not there.
fn read_json(p: &Path) -> Result<Option<serde_json::Value>, Error> {
    let text = match std::fs::read_to_string(p) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io(format!("reading {}", p.display()))(e)),
    };
    serde_json::from_str(text.trim_start_matches('\u{feff}')).map(Some).map_err(|e| Error::Invalid(format!("{} is not JSON: {e}", p.display())))
}

/// OWML's folder: the `owmlPath` in OWMM's settings, or OWMM's default where it has written no
/// settings (ow-mods/ow-mod-man owmods_core/src/file.rs get_app_path, get_default_owml_path).
fn owml_dir(roaming: &Path) -> Result<PathBuf, Error> {
    let settings = roaming.join("ow-mods").join("ow-mod-man").join("data").join("settings.json");
    match read_json(&settings)? {
        None => Ok(roaming.join("OuterWildsModManager").join("OWML")),
        Some(v) => match v["owmlPath"].as_str().map(PathBuf::from) {
            Some(p) if p.is_absolute() => Ok(p),
            _ => Err(Error::Invalid(format!("{} names no absolute owmlPath", settings.display()))),
        },
    }
}

/// OWML's config names a game folder, and it is not `game`. Both are compared as they resolve
/// on disk (a Steam library reached through a junction); a folder that does not resolve is not
/// taken as another copy, since missing the mod leaves two mods turning one camera.
fn owml_starts_another(owml: &Path, game: &Path) -> Result<bool, Error> {
    let Some(v) = read_json(&owml.join("OWML.Config.json"))? else { return Ok(false) };
    let Some(started) = v["gamePath"].as_str() else { return Ok(false) };
    match (std::fs::canonicalize(started), std::fs::canonicalize(game)) {
        (Ok(a), Ok(b)) => Ok(key(&a) != key(&b)),
        _ => Ok(false),
    }
}

/// Every folder under `mods` with a manifest.json whose `uniqueName` is `unique_name`, without
/// one inside another. A junction or link below `mods` is not gone into: nothing is taken out
/// through one.
fn folders_of(mods: &Path, unique_name: &str) -> Result<Vec<PathBuf>, Error> {
    let mut out: Vec<PathBuf> = Vec::new();
    let mut stack = vec![mods.to_path_buf()];
    while let Some(d) = stack.pop() {
        for e in std::fs::read_dir(&d).map_err(io(format!("listing {}", d.display())))? {
            let p = e.map_err(io(format!("listing {}", d.display())))?.path();
            match kind_of(&p)? {
                Kind::Dir => stack.push(p),
                Kind::File if p.file_name().is_some_and(|n| n.eq_ignore_ascii_case("manifest.json")) => {
                    // Another author's manifest that is not UTF-8 JSON cannot be ours, and is
                    // OWML's to complain of.
                    let bytes = std::fs::read(&p).map_err(io(format!("reading {}", p.display())))?;
                    let ours = std::str::from_utf8(&bytes)
                        .ok()
                        .and_then(|t| serde_json::from_str::<serde_json::Value>(t.trim_start_matches('\u{feff}')).ok())
                        .is_some_and(|v| v["uniqueName"].as_str().is_some_and(|n| n.eq_ignore_ascii_case(unique_name)));
                    if ours {
                        out.push(d.clone());
                    }
                }
                _ => {}
            }
        }
    }
    out.sort();
    let mut outer: Vec<PathBuf> = Vec::new();
    for d in out {
        if !outer.iter().any(|o| within(&d, o)) {
            outer.push(d);
        }
    }
    Ok(outer)
}

/// OWML loads the mod in `dir`: its config.json, or default-config.json without one, does not
/// say `"enabled": false`. OWML's own default is enabled (ModConfig.Enabled = true).
fn enabled(dir: &Path) -> Result<bool, Error> {
    for name in ["config.json", "default-config.json"] {
        if let Some(v) = read_json(&dir.join(name))? {
            return Ok(v["enabled"].as_bool() != Some(false));
        }
    }
    Ok(true)
}

/// Why a file in the mod's folder `dir` is the mod's, or `None` when nothing shows it is.
fn why_ours(table: &Table, dir: &Path, p: &Path) -> Result<Option<String>, Error> {
    let top = p.parent().is_some_and(|d| key(d) == key(dir));
    let name = p.file_name().expect("a file path has a name").to_string_lossy().to_ascii_lowercase();
    if top {
        let what = match name.as_str() {
            "manifest.json" => Some("the mod's manifest, which names it to OWML"),
            "default-config.json" => Some("the mod's default settings"),
            "config.json" => Some("the mod's settings, as OWML keeps them for it"),
            ".headtracking-state.json" => Some("the install record Lopari writes beside the mod"),
            _ => None,
        };
        if let Some(w) = what {
            return Ok(Some(w.into()));
        }
    }
    if is_binary(p) {
        let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
        let h = format!("{:x}", Sha256::digest(&bytes));
        if let Some(from) = table.builds.get(&h) {
            return Ok(Some(format!("its SHA-256 matches {from}")));
        }
        if !table.vendored.contains_key(&h) && carries_mark(&bytes) {
            return Ok(Some("it carries the CameraUnlock mark".into()));
        }
        return Ok(None);
    }
    Ok(distinct_name(p).then(|| "a name only the mod uses".into()))
}

/// Looks for `m` in the OWML that OWMM keeps under `roaming`, for the game in `game`.
pub(super) fn find(table: &Table, m: &Mod, o: &Owml, game: &Path, roaming: &Path, lopari_receipts: &Path) -> Result<Option<Found>, Error> {
    let owml = owml_dir(roaming)?;
    // OWML starts the game its config names; a copy of the game elsewhere runs without it.
    if owml_starts_another(&owml, game)? {
        return Ok(None);
    }
    let mods = match kind_of(&owml.join("Mods"))? {
        Kind::Missing => return Ok(None),
        Kind::Dir => owml.join("Mods"),
        // A Mods folder kept on another drive: the files are looked at, and taken out, where it leads.
        Kind::Link => std::fs::canonicalize(owml.join("Mods")).map_err(io(format!("following {}", owml.join("Mods").display())))?,
        Kind::File => return Err(Error::Invalid(format!("{} is a file, not OWML's Mods folder", owml.join("Mods").display()))),
    };
    let rel = |p: &Path| p.strip_prefix(&mods).expect("found under the Mods folder").to_string_lossy().replace('\\', "/");
    let (mut steps, mut left, mut loads) = (Vec::new(), Vec::new(), Vec::new());
    for dir in folders_of(&mods, &o.unique_name)? {
        if !enabled(&dir)? {
            continue;
        }
        for f in walk(&dir)? {
            match why_ours(table, &dir, &f)? {
                Some(why) => {
                    if is_binary(&f) {
                        loads.push(rel(&f));
                    }
                    steps.push(Step::Remove { path: f, why });
                }
                None => left.push(Left { path: f, why: "in the mod's folder, but nothing shows it is the mod's own: another mod or the player may have put it there".into() }),
            }
        }
    }
    if loads.is_empty() {
        return Ok(None);
    }
    let package = m.repo.trim_end_matches("-headtracking").to_string();
    let mut unsupported = Vec::new();
    for r in receipts(lopari_receipts, game, &[package])? {
        if !r.patches.is_empty() || r.jvm_site {
            unsupported.push("Lopari's receipt records a patched game file or a site JVM config".into());
        }
        steps.push(Step::MoveReceipt { path: r.path, why: "Lopari's record of the install, which Lopari's own uninstall deletes".into() });
    }
    Ok(Some(Found {
        names: vec![m.name.clone()],
        repos: vec![m.repo.clone()],
        root: mods,
        game: None,
        loads,
        steps,
        left,
        unsupported,
        blocked: Vec::new(),
        place: crate::msg!("oldmod.rust.place.owml"),
        tidy_folders: true,
    }))
}
