// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What an install left on this machine to say what it put in the game folder: the
//! `.headtracking-state.json` the mods' own installers write, and Lopari's receipts.

use std::path::{Path, PathBuf};

use super::disk::{io, join, key, kind_of, Kind};
use super::table::relative_ok;
use crate::Error;

/// What one install's `.headtracking-state.json` says.
pub(super) struct State {
    pub(super) path: PathBuf,
    /// `framework.installed_by_us`, where the file says.
    pub(super) installed_by_us: Option<bool>,
    /// `framework.type`: the shared uninstall body trusts `installed_by_us` only for the
    /// framework it names.
    pub(super) kind: Option<String>,
}

pub(super) fn read_state(dir: &Path) -> Result<Option<State>, Error> {
    let path = dir.join(".headtracking-state.json");
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io(format!("reading {}", path.display()))(e)),
    };
    let bad = |what: &str| Error::Invalid(format!("{} {what}", path.display()));
    let v: serde_json::Value = serde_json::from_str(text.trim_start_matches('\u{feff}')).map_err(|e| bad(&format!("is not JSON: {e}")))?;
    let installed_by_us = match &v["framework"]["installed_by_us"] {
        serde_json::Value::Null => None,
        serde_json::Value::Bool(b) => Some(*b),
        _ => return Err(bad("has a framework.installed_by_us that is not true or false")),
    };
    Ok(Some(State { installed_by_us, kind: v["framework"]["type"].as_str().map(str::to_string), path }))
}

/// A framework's name as the state files, manifests and table write it (`BepInEx`,
/// `BepInEx5`, `ASILoader`, `AsiLoader`), reduced to compare: lowercase letters only.
pub(super) fn framework(kind: &str) -> String {
    kind.chars().filter(char::is_ascii_alphabetic).collect::<String>().to_ascii_lowercase()
}

/// A Lopari receipt for an install in the folder being looked at.
pub(super) struct Receipt {
    pub(super) path: PathBuf,
    /// Lopari rebuilt it from an install older than its receipts: its hashes are whatever was
    /// on disk then, so it is no evidence, but it still goes so Lopari stops listing the mod.
    pub(super) legacy: bool,
    pub(super) loader_by_us: bool,
    /// (absolute path, SHA-256 when installed, source)
    pub(super) files: Vec<(PathBuf, String, String)>,
    /// (original, where Lopari moved it)
    pub(super) backups: Vec<(PathBuf, PathBuf)>,
    /// (patched file, where Lopari kept it before patching)
    pub(super) patches: Vec<(PathBuf, PathBuf)>,
    /// Lopari wrote a site JVM config for the install.
    pub(super) jvm_site: bool,
}

/// A path a receipt or state file gives, relative to `root`: checked to stay in the game folder.
fn recorded(root: &Path, p: &str, bad: &dyn Fn(&str) -> Error) -> Result<PathBuf, Error> {
    let rel = p.replace('\\', "/");
    if !relative_ok(&rel) {
        return Err(bad(&format!("names {p:?}, which is not a path inside the game folder")));
    }
    Ok(join(root, &rel))
}

/// Lopari's receipts for our packages (`%APPDATA%\Lopari\receipts\<game>\<package>.json`,
/// where a head tracking mod's package and game id are its repo's name without
/// `-headtracking`) whose install is `root`. Receipts of other packages are not read: they are
/// not ours, and one that does not parse should not stop Headstart elsewhere.
pub(super) fn receipts(dir: &Path, root: &Path, packages: &[String]) -> Result<Vec<Receipt>, Error> {
    let mut out = Vec::new();
    for pkg in packages {
        let g = dir.join(pkg);
        match kind_of(&g)? {
            Kind::Dir => {}
            Kind::Missing => continue,
            _ => return Err(Error::Invalid(format!("{} is not a folder of Lopari's receipts", g.display()))),
        }
        let path = g.join(format!("{pkg}.json"));
        match kind_of(&path)? {
            Kind::File => {}
            Kind::Missing => continue,
            _ => return Err(Error::Invalid(format!("{} is not a plain file", path.display()))),
        }
        if let Some(receipt) = read_receipt(path, root, packages)? {
            out.push(receipt);
        }
    }
    Ok(out)
}

/// The receipt at `path`, when it is for one of `packages` installed in `root`.
fn read_receipt(path: PathBuf, root: &Path, packages: &[String]) -> Result<Option<Receipt>, Error> {
    let text = std::fs::read_to_string(&path).map_err(io(format!("reading {}", path.display())))?;
    let bad = |what: &str| Error::Invalid(format!("Lopari's receipt {} {what}", path.display()));
    let v: serde_json::Value = serde_json::from_str(text.trim_start_matches('\u{feff}')).map_err(|e| bad(&format!("is not JSON: {e}")))?;
    let install = v["installPath"].as_str().ok_or_else(|| bad("has no installPath"))?;
    if key(Path::new(install)) != key(root) {
        return Ok(None);
    }
    let package = v["packageId"].as_str().ok_or_else(|| bad("has no packageId"))?;
    if !packages.iter().any(|p| p.eq_ignore_ascii_case(package)) {
        return Ok(None);
    }
    let base_ok = |e: &serde_json::Value| -> Result<bool, Error> {
        match e["base"].as_str() {
            None | Some("game_root") => Ok(true),
            Some("mod_home") => Ok(false),
            Some(other) => Err(bad(&format!("names a base {other:?} Headstart does not know"))),
        }
    };
    let mut files = Vec::new();
    for (list, path_key, default_source) in [("files", "path", None), ("runtimeRequirements", "target", Some("runtime"))] {
        for e in v[list].as_array().into_iter().flatten() {
            if !base_ok(e)? {
                continue;
            }
            let p = e[path_key].as_str().ok_or_else(|| bad(&format!("has a {list} entry with no {path_key}")))?;
            let h = e["sha256"].as_str().ok_or_else(|| bad(&format!("has no sha256 for {p}")))?.to_lowercase();
            let source = match default_source {
                Some(s) => s.to_string(),
                None => e["source"].as_str().ok_or_else(|| bad(&format!("has no source for {p}")))?.to_string(),
            };
            files.push((recorded(root, p, &bad)?, h, source));
        }
    }
    let mut backups = Vec::new();
    for b in v["backups"].as_array().into_iter().flatten() {
        if !base_ok(b)? {
            continue;
        }
        let o = b["path"].as_str().ok_or_else(|| bad("has a backup with no path"))?;
        let to = b["backupPath"].as_str().ok_or_else(|| bad(&format!("has no backupPath for {o}")))?;
        backups.push((recorded(root, o, &bad)?, recorded(root, to, &bad)?));
    }
    let mut patches = Vec::new();
    for p in v["patches"].as_array().into_iter().flatten() {
        let target = p["target"].as_str().ok_or_else(|| bad("has a patch with no target"))?;
        let to = p["backupPath"].as_str().ok_or_else(|| bad(&format!("has no backupPath for the patched {target}")))?;
        patches.push((recorded(root, target, &bad)?, recorded(root, to, &bad)?));
    }
    Ok(Some(Receipt {
        legacy: v["legacyImported"].as_bool() == Some(true),
        loader_by_us: v["loaderInstalledByUs"].as_bool() == Some(true),
        patches,
        jvm_site: v["jvmSiteConfig"].is_object(),
        files,
        backups,
        path,
    }))
}
