// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::path::{Path, PathBuf};

fn main() {
    tauri_build::build();
    check_webcam();
    move_resources_out_of_build_dir();
}

/// A build either carries the webcam tracker or is told where to download it
/// (src/webcam_pack.rs), and a release that does neither would have a webcam that never starts.
fn check_webcam() {
    const PACK: &str = "HEADSTART_WEBCAM_PACK";
    println!("cargo:rerun-if-env-changed={PACK}");
    let carried = resource_tops().iter().any(|top| top == "webcam");
    match (carried, std::env::var(PACK)) {
        (true, Err(_)) => {}
        (false, Ok(pack)) => {
            let pack: serde_json::Value = serde_json::from_str(&pack).unwrap_or_else(|e| panic!("{PACK}: {e}"));
            assert!(pack["url"].is_string() && pack["sha256"].is_string() && pack["size"].is_u64(), "{PACK} must have url, sha256 and size: {pack}");
        }
        (true, Ok(_)) => panic!("{PACK} is set in a build that carries the webcam tracker"),
        (false, Err(_)) => panic!("this build does not carry the webcam tracker, and {PACK} does not say where to download it"),
    }
}

/// tauri-build copies the bundle's resources into the folder three above OUT_DIR, which was
/// target/<profile> while cargo kept build scripts' output in build/<package>-<hash>/out. Since
/// cargo 1.100 it is build/<package>/<hash>/out, one deeper, so they land in
/// target/<profile>/build, and `tauri dev` (whose resource folder is the executable's) finds no
/// backend folder. The bundler reads resources from their sources, so only the debug and
/// release folders the app runs from need them; this moves them there.
fn move_resources_out_of_build_dir() {
    let out_dir = PathBuf::from(std::env::var_os("OUT_DIR").expect("cargo sets OUT_DIR"));
    let Some(copied_to) = out_dir.ancestors().nth(3) else { return };
    if copied_to.file_name().is_none_or(|n| n != "build") {
        return;
    }
    let Some(profile) = copied_to.parent() else { return };
    for top in resource_tops() {
        let from = copied_to.join(&top);
        if !from.exists() {
            continue;
        }
        if let Err(e) = merge_into(&from, &profile.join(&top)) {
            panic!("moving the copied resource {} into {}: {e}", from.display(), profile.display());
        }
    }
}

/// The first component of every resource's installed path: tauri.conf.json, with the target's
/// platform config and the CLI's --config (TAURI_CONFIG) merged over it as Tauri does.
fn resource_tops() -> Vec<String> {
    let read = |name: &str| -> Option<serde_json::Value> {
        let text = std::fs::read_to_string(name).ok()?;
        Some(serde_json::from_str(&text).unwrap_or_else(|e| panic!("{name}: {e}")))
    };
    let mut config = read("tauri.conf.json").expect("tauri.conf.json is beside build.rs");
    let platform = match std::env::var("CARGO_CFG_TARGET_OS").as_deref() {
        Ok("windows") => "windows",
        Ok("macos") => "macos",
        Ok("linux") => "linux",
        _ => "",
    };
    if let Some(patch) = read(&format!("tauri.{platform}.conf.json")) {
        merge_patch(&mut config, &patch);
    }
    if let Ok(cli) = std::env::var("TAURI_CONFIG") {
        if let Ok(patch) = serde_json::from_str(&cli) {
            merge_patch(&mut config, &patch);
        }
    }
    let installed: Vec<String> = match &config["bundle"]["resources"] {
        serde_json::Value::Object(map) => map.values().filter_map(|v| v.as_str().map(str::to_owned)).collect(),
        // A list installs each source at its own relative path, with `..` written `_up_`.
        serde_json::Value::Array(list) => list.iter().filter_map(|v| v.as_str().map(|s| s.replace("..", "_up_"))).collect(),
        _ => Vec::new(),
    };
    let mut tops: Vec<String> = installed
        .iter()
        .filter_map(|p| p.split(['/', '\\']).find(|c| !c.is_empty() && *c != ".").map(str::to_owned))
        .collect();
    tops.sort();
    tops.dedup();
    tops
}

/// RFC 7396, which Tauri merges its config files by: null removes a key.
fn merge_patch(target: &mut serde_json::Value, patch: &serde_json::Value) {
    let serde_json::Value::Object(patch) = patch else {
        *target = patch.clone();
        return;
    };
    if !target.is_object() {
        *target = serde_json::Value::Object(Default::default());
    }
    let map = target.as_object_mut().expect("made an object above");
    for (key, value) in patch {
        if value.is_null() {
            map.remove(key);
        } else {
            merge_patch(map.entry(key.clone()).or_insert(serde_json::Value::Null), value);
        }
    }
}

/// Moves `from` to `to`, a file or a folder; a folder's files replace those of the same name
/// already in `to`, and its others stay (scripts/prune-stale-resources.mjs removes stale ones).
fn merge_into(from: &Path, to: &Path) -> std::io::Result<()> {
    if from.is_dir() {
        std::fs::create_dir_all(to)?;
        for entry in std::fs::read_dir(from)? {
            let entry = entry?;
            merge_into(&entry.path(), &to.join(entry.file_name()))?;
        }
        std::fs::remove_dir(from)
    } else {
        if to.is_dir() {
            std::fs::remove_dir_all(to)?;
        }
        if std::fs::rename(from, to).is_err() {
            std::fs::copy(from, to)?;
            std::fs::remove_file(from)?;
        }
        Ok(())
    }
}
