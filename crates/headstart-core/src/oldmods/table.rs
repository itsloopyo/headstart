// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! `data/old-mods.json`, generated from the mod repos by `pixi run old-mods-table`: the files
//! each mod's installer puts in a game folder, the loaders the repos vendor, and the SHA-256 of
//! every build of the mods' binaries the repos hold.

use std::collections::BTreeMap;
use std::sync::OnceLock;

use serde::{Deserialize, Serialize};

pub(super) const TABLE_JSON: &str = include_str!("../../data/old-mods.json");

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Table {
    pub schema: u32,
    pub mods: Vec<Mod>,
    /// The repos' own builds of the binaries the mods install, by SHA-256, with where each was.
    pub builds: BTreeMap<String, String>,
    /// Third-party loaders the repos vendor (Ultimate ASI Loader, REFramework, MelonLoader), by
    /// SHA-256. A game or another mod can carry the same file.
    pub vendored: BTreeMap<String, String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Mod {
    pub repo: String,
    pub name: String,
    pub game: String,
    /// The game's executable relative to the folder the mod installs into, with `/`.
    pub exe: String,
    pub strategy: Option<String>,
    pub files: Vec<ModFile>,
    pub loaders: Vec<Loader>,
    /// What this mod's installer does that Headstart does not undo (an uninstall of its own the
    /// generator cannot read). A mod with any is named, not removed.
    pub unsupported: Vec<String>,
    /// Game assemblies a patcher rewrote, which its uninstall puts back.
    #[serde(default)]
    pub patches: Vec<Patch>,
    /// Lines or keys the mod's installer added to a file shared with other mods.
    #[serde(default)]
    pub edits: Vec<Edit>,
    /// The site JVM config a Java agent install writes beside the game.
    #[serde(default)]
    pub jvm_site: Option<JvmSite>,
    /// The mod goes in BeamNG's user folder, not beside the game, and `files` is empty.
    #[serde(default)]
    pub beamng: Option<BeamNg>,
    /// The mod goes in through Outer Wilds Mod Manager into OWML's Mods folder, not beside the
    /// game, and `files` is empty.
    #[serde(default)]
    pub owml: Option<Owml>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Patch {
    /// The assembly, relative to the game folder.
    pub target: String,
    /// What the patched assembly carries in its bytes, and a clean one does not.
    pub markers: Vec<String>,
    /// Where an installer kept a copy of the assembly before patching it, in the order they are
    /// tried.
    pub backups: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields, tag = "kind", rename_all = "snake_case")]
pub enum Edit {
    /// UE4SS's Mods/mods.txt: the `<name> : 1` line that turns the mod on.
    ModsTxt { path: String, name: String },
    /// A JSON object other mods share (CET's bindings.json): the mod's `key` in it, and the
    /// `stale` snapshots the installer took of the file before adding it.
    JsonKey { path: String, key: String, stale: Vec<String> },
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct JvmSite {
    pub path: String,
    /// The mod's agent jars, this release's and older ones': a site config that names one is
    /// the mod's.
    pub jars: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct BeamNg {
    /// Relative to BeamNG's user folder.
    pub files: Vec<ModFile>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Owml {
    /// The `uniqueName` in the mod's manifest.json.
    pub unique_name: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ModFile {
    pub path: String,
    pub role: Role,
    /// The installer moves a file of the game's aside to put this one in place.
    #[serde(default)]
    pub backup: bool,
    /// Where the installer moved the game's file, when it is not one of the backup names
    /// Headstart looks for beside it.
    #[serde(default)]
    pub original: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Role {
    /// The mod's own build.
    Plugin,
    /// A vendored loader at a proxy DLL's name, or a file put over one of the game's.
    Proxy,
    /// The mod's settings.
    Config,
    /// What the mod writes as it runs: logs, older names its uninstall still removes.
    Leftover,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Loader {
    pub kind: Option<String>,
    pub detect: Vec<String>,
    /// Every file the loader's vendored archive and its seeds put in the game folder.
    pub files: Vec<LoaderFile>,
    /// The folders it loads other mods from, relative to the game folder, when the loader's kind
    /// does not say.
    #[serde(default)]
    pub mod_dirs: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct LoaderFile {
    pub path: String,
    pub sha256: String,
}

/// The table, parsed once. It is checked in and tested, so a table that does not parse is
/// a broken build.
pub(super) fn table() -> &'static Table {
    static TABLE: OnceLock<Table> = OnceLock::new();
    TABLE.get_or_init(|| parse(TABLE_JSON).unwrap_or_else(|e| panic!("data/old-mods.json: {e}")))
}

pub(super) fn relative_ok(p: &str) -> bool {
    !p.is_empty()
        && !p.contains('\\')
        && !p.starts_with('/')
        && !p.contains(':')
        && p.split('/').all(|c| !c.is_empty() && c != "." && c != "..")
}

fn is_sha256(h: &str) -> bool {
    h.len() == 64 && h.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

pub(super) fn parse(text: &str) -> Result<Table, String> {
    let t: Table = serde_json::from_str(text).map_err(|e| e.to_string())?;
    if t.schema != 2 {
        return Err(format!("schema {} is not 2", t.schema));
    }
    if t.mods.is_empty() {
        return Err("no mods".into());
    }
    for m in &t.mods {
        let at = |what: &str| format!("{}: {what}", m.repo);
        if !m.repo.ends_with("-headtracking") {
            return Err(at("the repo is not a *-headtracking repo"));
        }
        if m.name.trim().is_empty() || m.game.trim().is_empty() {
            return Err(at("no name or no game"));
        }
        if !relative_ok(&m.exe) || !m.exe.to_ascii_lowercase().ends_with(".exe") {
            return Err(at(&format!("exe {:?} is not a relative path to an .exe", m.exe)));
        }
        let paths = m
            .files
            .iter()
            .flat_map(|f| std::iter::once(&f.path).chain(&f.original))
            .chain(m.loaders.iter().flat_map(|l| l.detect.iter().chain(l.files.iter().map(|f| &f.path)).chain(&l.mod_dirs)))
            .chain(m.patches.iter().flat_map(|p| std::iter::once(&p.target).chain(&p.backups)))
            .chain(m.edits.iter().flat_map(|e| match e {
                Edit::ModsTxt { path, .. } => vec![path],
                Edit::JsonKey { path, stale, .. } => std::iter::once(path).chain(stale).collect(),
            }))
            .chain(m.jvm_site.iter().map(|j| &j.path))
            .chain(m.beamng.iter().flat_map(|b| b.files.iter().map(|f| &f.path)));
        for p in paths {
            if !relative_ok(p) {
                return Err(at(&format!("{p:?} is not a relative path with /")));
            }
        }
        if m.patches.iter().any(|p| p.markers.is_empty() || p.markers.iter().any(|k| k.trim().is_empty())) {
            return Err(at("a patch with no marker to tell a patched assembly from a clean one"));
        }
        if m.jvm_site.as_ref().is_some_and(|j| j.jars.is_empty() || j.jars.iter().any(|k| k.trim().is_empty())) {
            return Err(at("a site JVM config with no jar to tell it is the mod's"));
        }
        if m.edits.iter().any(|e| match e {
            Edit::ModsTxt { name, .. } => name.trim().is_empty() || name.contains(':'),
            Edit::JsonKey { key, .. } => key.trim().is_empty(),
        }) {
            return Err(at("an edit with no line or key to take out"));
        }
        if m.beamng.is_some() && (!m.files.is_empty() || !m.loaders.is_empty() || m.owml.is_some()) {
            return Err(at("a BeamNG mod names files beside the game"));
        }
        for f in m.loaders.iter().flat_map(|l| &l.files) {
            if !is_sha256(&f.sha256) {
                return Err(at(&format!("{}'s {:?} is not a lowercase SHA-256", f.path, f.sha256)));
            }
        }
        match &m.owml {
            Some(o) if o.unique_name.trim().is_empty() || !m.files.is_empty() || !m.loaders.is_empty() => {
                return Err(at("an OWML mod names a uniqueName and no files or loaders of its own in the game folder"));
            }
            // The OWML planner looks at OWML's Mods folder alone, so it would not see another mod
            // installed beside the same game.
            Some(_) if t.mods.iter().filter(|o| o.exe.eq_ignore_ascii_case(&m.exe)).count() > 1 => {
                return Err(at(&format!("an OWML mod shares {} with another mod", m.exe)));
            }
            Some(_) => {}
            None if m.files.is_empty() && m.unsupported.is_empty() && m.beamng.is_none() => return Err(at("names no files")),
            None => {}
        }
        // The BeamNG planner looks at BeamNG's user folder alone, as the OWML one does at OWML's.
        if m.beamng.is_some() && t.mods.iter().filter(|o| o.exe.eq_ignore_ascii_case(&m.exe)).count() > 1 {
            return Err(at(&format!("a BeamNG mod shares {} with another mod", m.exe)));
        }
    }
    for (hash, from) in t.builds.iter().chain(&t.vendored) {
        if !is_sha256(hash) {
            return Err(format!("{hash:?} is not a lowercase SHA-256"));
        }
        if from.is_empty() {
            return Err(format!("{hash} says nothing of where it is from"));
        }
    }
    if let Some(h) = t.builds.keys().find(|h| t.vendored.contains_key(*h)) {
        return Err(format!("{h} is both a build and a vendored loader"));
    }
    Ok(t)
}
