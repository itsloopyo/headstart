// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The backends Headstart has, read from `backend/<name>/manifest.toml`. Each manifest says
//! which DLL to load and which games are its own, so a backend is added by dropping its
//! folder in and removed by deleting it.

use std::cell::RefCell;
use std::collections::HashMap;
use std::path::{Component, Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::catalog::{self, CatalogGame, SeenIn, PROFILES_DIR};
use crate::engine::{self, Confidence, EngineMatch, GameEngine, Probe};
use crate::package::{Catalog, Entry as PackageEntry};
use crate::profiled::{self, ProcessFacts, Profiled};
use crate::Error;

pub(crate) const MANIFEST_NAME: &str = "manifest.toml";
/// Beside a manifest in a development build only: the `[[game]]` tables of the backend's
/// pre-release games, which live in the private headstart-prerelease repository
/// (scripts/prerelease.mjs) and never reach a release build.
pub(crate) const PRERELEASE_GAMES_NAME: &str = "manifest.prerelease.toml";

/// The backends that check for running anti-cheat as they load and while loaded
/// (native/common/src/anticheat_guard.h), and so may be offered a game started without
/// its anti-cheat: every native backend, not the Unity Mono one, whose C# reader refuses it.
const GUARDED_BACKENDS: &[&str] = &[
    "4a", "anvil", "arx", "asobo", "asura", "aurora", "avalanche1", "avalanche2", "bedrock", "bondi", "bugbear", "cathode", "cdc", "creation", "criterion", "cry", "ctg", "dark", "dawn", "decima", "dunia", "evolution", "exported", "frostbite", "gamebryo", "hpl", "hpl3", "idtech", "idtech5", "iw", "java",
    "kex-dark", "kunos", "lionhead", "lithtech", "maxfx", "mtf", "naughtydog", "nms", "obscure", "odyssey", "pdb", "rage", "re-engine", "red", "red2", "red3", "renderware", "respawn", "saber", "source", "stormworks", "thekla", "titanium", "unity-il2cpp", "unreal", "unreal2", "volition",
];

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
struct ManifestFile {
    name: String,
    label: String,
    about: Option<String>,
    dll: Option<String>,
    dll_x86: Option<String>,
    #[serde(default)]
    needs_profile: bool,
    #[serde(default)]
    stereo: bool,
    #[serde(default)]
    game: Vec<GameFile>,
    #[serde(default)]
    package: Vec<PackageSeen>,
}

/// One `[[package]]`: what HeadStart says of a package of the catalog that the backend loads. It is
/// here and not in the catalog, whose entries the HeadStarts already out refuse with a key they do
/// not know.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PackageSeen {
    /// The package's id in the catalog.
    pub id: String,
    /// As a profile's `[game] seen_in`.
    pub seen_in: Vec<SeenIn>,
    /// The dev build inherits seen_in unless the manifest lists its modes separately.
    pub dev_seen_in: Option<Vec<SeenIn>>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
struct PrereleaseGamesFile {
    game: Vec<GameFile>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
struct GameFile {
    label: Option<String>,
    about: Option<String>,
    detector: Option<String>,
    #[serde(default)]
    exe: Vec<String>,
    #[serde(default)]
    files: Vec<String>,
    #[serde(default)]
    modules: Vec<String>,
    #[serde(default)]
    product: Vec<String>,
    #[serde(default)]
    company: Vec<String>,
    #[serde(default)]
    description: Vec<String>,
    stereo: Option<bool>,
    #[serde(default)]
    vr_full_size: bool,
}

/// One `[[game]]` rule: every condition it gives must hold, and a list holds when any
/// of its entries does.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Game {
    pub label: String,
    pub about: Option<String>,
    pub detector: Option<GameEngine>,
    pub exe: Vec<String>,
    /// Paths from the executable's folder, `..` first for a parent folder.
    pub files: Vec<String>,
    pub modules: Vec<String>,
    pub product: Vec<String>,
    pub company: Vec<String>,
    pub description: Vec<String>,
    /// Whether these games are drawn in 3D, where that is not what the backend says of all of its games.
    pub stereo: Option<bool>,
    /// As [`EngineInfo::vr_full_size`].
    pub vr_full_size: bool,
}

impl Game {
    fn same_conditions(&self, other: &Game) -> bool {
        let lower = |v: &[String]| v.iter().map(|s| s.to_ascii_lowercase()).collect::<Vec<_>>();
        self.detector == other.detector
            && lower(&self.exe) == lower(&other.exe)
            && lower(&self.files) == lower(&other.files)
            && lower(&self.modules) == lower(&other.modules)
            && lower(&self.product) == lower(&other.product)
            && lower(&self.company) == lower(&other.company)
            && lower(&self.description) == lower(&other.description)
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Backend {
    pub name: String,
    pub label: String,
    pub about: Option<String>,
    pub manifest: PathBuf,
    /// The 64-bit DLL; a backend has this, `dll_x86`, or both.
    pub dll: Option<PathBuf>,
    pub dll_x86: Option<PathBuf>,
    /// The backend refuses a game no profile names, so Headstart does not offer it one.
    pub needs_profile: bool,
    /// The backend draws its games in 3D, but for one whose profile says it does not
    /// (`CatalogGame::stereo_off`).
    pub stereo: bool,
    pub games: Vec<Game>,
    pub packages: Vec<PackageSeen>,
    /// The profiles in its `profiles` folder, read by `Backends::load`.
    pub profiles: Vec<CatalogGame>,
}

impl Backend {
    fn dlls(&self) -> impl Iterator<Item = &PathBuf> + '_ {
        self.dll.iter().chain(self.dll_x86.iter())
    }

    fn dll_names(&self) -> impl Iterator<Item = String> + '_ {
        self.dlls()
            .map(|p| p.file_name().expect("a checked DLL path names a file").to_string_lossy().into_owned())
    }
}

/// A directory entry, as `files` rules see one.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    pub name: String,
    pub is_dir: bool,
}

/// Lists a folder for `files` rules. A folder that does not exist has nothing in it.
fn list_dir(dir: &Path) -> Result<Vec<Entry>, Error> {
    let read = match std::fs::read_dir(dir) {
        Ok(r) => r,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(e) => return Err(Error::Io { what: format!("listing {}", dir.display()), source: e }),
    };
    let mut out = Vec::new();
    for e in read {
        let e = e.map_err(|e| Error::Io { what: format!("listing {}", dir.display()), source: e })?;
        let is_dir = e.file_type().map_err(|err| Error::Io { what: format!("reading {}", e.path().display()), source: err })?.is_dir();
        out.push(Entry { name: e.file_name().to_string_lossy().into_owned(), is_dir });
    }
    Ok(out)
}

/// `list`, asking it for each folder once and answering from that after. The `files` rules of
/// several backends and profiles look in the same folders, the game's own first of all, so one
/// identification reads each from the disk once. A listing that fails is not kept.
fn listed_once<'a>(list: &'a dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> impl Fn(&Path) -> Result<Vec<Entry>, Error> + 'a {
    let listed: RefCell<HashMap<PathBuf, Vec<Entry>>> = RefCell::new(HashMap::new());
    move |dir: &Path| {
        let known = listed.borrow().get(dir).cloned();
        if let Some(entries) = known {
            return Ok(entries);
        }
        let entries = list(dir)?;
        listed.borrow_mut().insert(dir.to_path_buf(), entries.clone());
        Ok(entries)
    }
}

/// Case-insensitive, with `*` for any run of characters and `?` for one.
pub fn glob(pattern: &str, text: &str) -> bool {
    if !pattern.contains(['*', '?']) {
        return pattern.chars().flat_map(char::to_lowercase).eq(text.chars().flat_map(char::to_lowercase));
    }
    let p: Vec<char> = pattern.chars().flat_map(char::to_lowercase).collect();
    let t: Vec<char> = text.chars().flat_map(char::to_lowercase).collect();
    let (mut pi, mut ti) = (0, 0);
    let mut star: Option<(usize, usize)> = None;
    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == t[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star = Some((pi, ti));
            pi += 1;
        } else if let Some((sp, st)) = star {
            pi = sp + 1;
            ti = st + 1;
            star = Some((sp, st + 1));
        } else {
            return false;
        }
    }
    p[pi..].iter().all(|c| *c == '*')
}

/// A `files` entry split into how many folders up it starts and the names below that.
pub(crate) fn split_files_path(path: &str) -> Result<(usize, Vec<&str>), String> {
    let parts: Vec<&str> = path.split(['/', '\\']).collect();
    let ups = parts.iter().take_while(|p| **p == "..").count();
    let names = &parts[ups..];
    if names.is_empty() || names.iter().any(|n| n.is_empty() || *n == "." || *n == ".." || n.contains(':')) {
        return Err(format!(
            "files entry '{path}' is not a path from the executable's folder (names separated by /, with any '..' first)"
        ));
    }
    Ok((ups, names.to_vec()))
}

/// The first path under `dir` that `names` match, one glob per folder level.
pub(crate) fn find_path(dir: &Path, names: &[&str], list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> Result<Option<PathBuf>, Error> {
    let (first, rest) = names.split_first().expect("a checked files path has a name");
    let mut entries = list(dir)?;
    entries.sort_by(|a, b| a.name.cmp(&b.name));
    for e in entries.iter().filter(|e| glob(first, &e.name)) {
        if rest.is_empty() {
            return Ok(Some(dir.join(&e.name)));
        }
        if e.is_dir {
            if let Some(found) = find_path(&dir.join(&e.name), rest, list)? {
                return Ok(Some(found));
            }
        }
    }
    Ok(None)
}

fn relative_file(manifest: &Path, field: &str, value: &str) -> Result<PathBuf, String> {
    let p = Path::new(value);
    if value.is_empty() || !p.components().all(|c| matches!(c, Component::Normal(_))) {
        return Err(format!("{field} '{value}' must be a path inside the backend's folder"));
    }
    Ok(manifest.parent().expect("a manifest is inside a folder").join(p))
}

/// Reads one manifest. `folder` is the name of the folder it is in, which the manifest's
/// `name` must equal. Files the manifest names are not looked for here. A manifest whose
/// games are all pre-release claims none itself; `load_backend` refuses a backend that
/// still claims nothing once its `manifest.prerelease.toml` is read.
pub fn parse(folder: &str, manifest: &Path, text: &str) -> Result<Backend, String> {
    let m: ManifestFile = toml::from_str(text).map_err(|e| e.to_string().trim_end().to_string())?;
    if m.name != folder {
        return Err(format!("name is '{}', but the folder is '{folder}'; they must be the same", m.name));
    }
    if m.label.trim().is_empty() {
        return Err("label is empty".to_string());
    }
    if m.dll.is_none() && m.dll_x86.is_none() {
        return Err("names no DLL; give dll, dll_x86 or both".to_string());
    }
    let dll = m.dll.as_deref().map(|d| relative_file(manifest, "dll", d)).transpose()?;
    let dll_x86 = m.dll_x86.as_deref().map(|d| relative_file(manifest, "dll_x86", d)).transpose()?;
    let mut games = Vec::new();
    for (i, g) in m.game.into_iter().enumerate() {
        games.push(parse_game(i + 1, g)?);
    }
    Ok(Backend {
        name: m.name,
        label: m.label,
        about: m.about,
        manifest: manifest.to_path_buf(),
        dll,
        dll_x86,
        needs_profile: m.needs_profile,
        stereo: m.stereo,
        games,
        packages: m.package,
        profiles: Vec::new(),
    })
}

/// Adds the `[[game]]` tables of a backend's `manifest.prerelease.toml` to it. Errors number
/// a table by its place in that file.
fn add_prerelease_games(b: &mut Backend, text: &str) -> Result<(), String> {
    let f: PrereleaseGamesFile = toml::from_str(text).map_err(|e| e.to_string().trim_end().to_string())?;
    if f.game.is_empty() {
        return Err("claims no games; add a [[game]] table or delete the file".to_string());
    }
    for (i, g) in f.game.into_iter().enumerate() {
        b.games.push(parse_game(i + 1, g)?);
    }
    Ok(())
}

/// The rule one `[[game]]` table gives. `n` is the table's place in the manifest, from 1,
/// which names it in errors.
fn parse_game(n: usize, g: GameFile) -> Result<Game, String> {
    let detector = match g.detector.as_deref() {
        None => None,
        Some(name) => Some(
            engine::DETECTORS.iter().find(|(d, _)| *d == name).map(|(_, e)| *e).ok_or_else(|| {
                let names: Vec<&str> = engine::DETECTORS.iter().map(|(d, _)| *d).collect();
                format!("[[game]] {n} names detector '{name}', which HeadStart does not have (it has {})", names.join(", "))
            })?,
        ),
    };
    let lists = [&g.exe, &g.files, &g.modules, &g.product, &g.company, &g.description];
    if detector.is_none() && lists.iter().all(|l| l.is_empty()) {
        return Err(format!(
            "[[game]] {n} has no conditions; give a detector or at least one of exe, files, modules, product, company, description"
        ));
    }
    if lists.iter().any(|l| l.iter().any(|s| s.trim().is_empty())) {
        return Err(format!("[[game]] {n} has an empty entry in a list"));
    }
    for f in &g.files {
        split_files_path(f).map_err(|e| format!("[[game]] {n}: {e}"))?;
    }
    let label = match (g.label, detector) {
        (Some(l), _) if !l.trim().is_empty() => l,
        (Some(_), _) => return Err(format!("[[game]] {n} has an empty label")),
        (None, Some(e)) => engine::label(e).to_string(),
        (None, None) => return Err(format!("[[game]] {n} needs a label, since it names no detector")),
    };
    Ok(Game {
        label,
        about: g.about,
        detector,
        exe: g.exe,
        files: g.files,
        modules: g.modules,
        product: g.product,
        company: g.company,
        description: g.description,
        stereo: g.stereo,
        vr_full_size: g.vr_full_size,
    })
}

/// What Headstart makes of a game: its engine, and the backend that claims it if one does.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct EngineInfo {
    pub engine: GameEngine,
    pub label: String,
    /// Whether one of Headstart's backends claims the game.
    pub supported: bool,
    /// The claiming backend and what it does, or "none".
    pub backend: String,
    /// Whether one of the claiming backend's profiles names the game; `None` when no
    /// backend claims it.
    pub profile: Option<Profiled>,
    /// The game loads the backend itself, as a plugin the player sets up (`scs`): HeadStart loads
    /// nothing into it.
    pub plugin: Option<String>,
    /// 3D works in the game: its backend draws it, and its profile does not turn it off. VR works in
    /// the same games, and in one with a package that draws it for a headset.
    pub stereo: bool,
    /// A package of the catalog is its head tracking. Whether that draws the game for a VR headset
    /// is the package's own to say, with the `vr` feature line once it is in the game.
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub packaged: bool,
    /// Automatic VR resolution leaves the game's eyes as large as the headset asks for: a game that keeps too much memory at each
    /// change of that says so in its `[[game]]`, and no package's game has been tried with it.
    #[serde(skip)]
    pub vr_full_size: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Identity {
    pub engine: EngineMatch,
    pub info: EngineInfo,
    /// The DLL of the backend that claims the game.
    pub dll: Option<PathBuf>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Backends {
    pub list: Vec<Backend>,
}

impl Backends {
    /// Reads every `<dir>/<name>/manifest.toml`. Any problem in any of them fails the
    /// whole load, with every problem found listed.
    pub fn load(dir: &Path) -> Result<Backends, Error> {
        let read = std::fs::read_dir(dir).map_err(|e| match e.kind() {
            std::io::ErrorKind::NotFound => Error::Invalid(format!(
                "HeadStart's backend folder {} is missing. The installer puts it in the folder HeadStart is installed in; run the HeadStart installer again to put it back.",
                dir.display()
            )),
            _ => Error::Io { what: format!("reading the backends folder {}", dir.display()), source: e },
        })?;
        let mut folders = Vec::new();
        for e in read {
            let e = e.map_err(|e| Error::Io { what: format!("reading the backends folder {}", dir.display()), source: e })?;
            if e.file_type().map_err(|err| Error::Io { what: format!("reading {}", e.path().display()), source: err })?.is_dir() {
                folders.push(e.path());
            }
        }
        folders.sort();
        let mut problems = Vec::new();
        let mut list = Vec::new();
        for folder in folders {
            if let Some(b) = load_backend(&folder, &mut problems) {
                list.push(b);
            }
        }
        if list.is_empty() && problems.is_empty() {
            problems.push(format!("there are no backends in {}", dir.display()));
        }
        problems.extend(conflicts(&list));
        if problems.is_empty() {
            Ok(Backends { list })
        } else {
            Err(Error::Invalid(format!("HeadStart could not load its backends:\n{}", problems.join("\n"))))
        }
    }

    /// Whether `file_name` is a backend's DLL: one of these, or one by its name, which a game
    /// may still have loaded from a set of backends this one took the place of.
    pub fn is_ours(&self, file_name: &str) -> bool {
        crate::process::is_backend(file_name) || self.list
            .iter()
            .flat_map(Backend::dlls)
            .any(|d| d.file_name().expect("a checked DLL path names a file").to_string_lossy().eq_ignore_ascii_case(file_name))
    }

    /// Whether any of Headstart's backends is loaded, from a process's module names.
    pub fn any_loaded(&self, module_names: &[String]) -> bool {
        module_names.iter().any(|n| self.is_ours(n))
    }

    /// The game's engine, the backend that claims it and the profile that names it,
    /// looking at the disk for `files` rules and asking `process` what only the running
    /// game can say. Two backends claiming one game is an error.
    pub fn identify(&self, probe: &Probe, process: &dyn ProcessFacts) -> Result<Identity, Error> {
        self.identify_with(probe, &listed_once(&list_dir), process)
    }

    /// As `identify`, but a game `catalog` has a package for is claimed by the backend that
    /// loads the package, named by the package's game, whatever else claims its executable.
    /// The anti-cheat a backend's profile names for the game still holds. The entry comes
    /// back with the identity, for the load to write its order.
    pub fn identify_packaged(
        &self,
        probe: &Probe,
        process: &dyn ProcessFacts,
        catalog: Option<&Catalog>,
    ) -> Result<(Identity, Option<PackageEntry>), Error> {
        self.claim_package(self.identify(probe, process)?, probe, catalog)
    }

    /// `claimed`, what `identify` made of the game in `probe`, unless `catalog` has a package for it.
    fn claim_package(&self, claimed: Identity, probe: &Probe, catalog: Option<&Catalog>) -> Result<(Identity, Option<PackageEntry>), Error> {
        let Some(entry) = catalog.map(|c| c.for_exe(Path::new(&probe.executable_name))).transpose()?.flatten() else {
            return Ok((claimed, None));
        };
        // What a profile that claimed the game says of its anti-cheat, and that it is pre-release,
        // still holds when a package is loaded in its place.
        let (refused_anticheat, manual_anticheat, prerelease, online_warning) = match &claimed.info.profile {
            Some(Profiled::Named { refused_anticheat, manual_anticheat, prerelease, online_warning, .. }) => {
                (*refused_anticheat, *manual_anticheat, prerelease.clone(), online_warning.clone())
            }
            _ => (None, None, None, None),
        };
        let name = entry.kind.backend();
        let mut engine = engine::identify(probe);
        engine.confidence = Confidence::High;
        let (dll, backend) = match self.list.iter().find(|b| b.name == name) {
            Some(b) => {
                let dll = if probe.x86 { b.dll_x86.clone() } else { b.dll.clone() };
                let backend = match dll {
                    Some(_) => format!("{}: loads {} from HeadStart's catalog", b.label, entry.name),
                    None => format!("{} (no {} build of it)", b.label, if probe.x86 { "32-bit" } else { "64-bit" }),
                };
                (dll, backend)
            }
            None => (None, format!("the {name} backend, which loads {}, and this HeadStart has none", entry.name)),
        };
        let profile = Profiled::Named {
            game: entry.game.name.clone(),
            path: PathBuf::new(),
            refused_anticheat,
            manual_anticheat,
            starts_without_anticheat: false,
            seated: false,
            prerelease,
            online_warning,
        };
        let info = EngineInfo { engine: engine.engine, label: entry.name.clone(), supported: dll.is_some(), backend, profile: Some(profile), plugin: None, stereo: false, packaged: true, vr_full_size: true };
        Ok((Identity { engine, info, dll }, Some(entry.clone())))
    }

    pub(crate) fn identify_with(
        &self,
        probe: &Probe,
        list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>,
        process: &dyn ProcessFacts,
    ) -> Result<Identity, Error> {
        let mut engine = engine::identify(probe);
        let mut claims = Vec::new();
        for b in &self.list {
            for g in &b.games {
                if let Some(evidence) = matches(g, probe, &engine, list)? {
                    claims.push((b, g, evidence));
                    break;
                }
            }
        }
        if claims.len() > 1 {
            let who: Vec<String> = claims.iter().map(|(b, g, _)| format!("{} ({}) in {}", b.name, g.label, b.manifest.display())).collect();
            return Err(Error::Invalid(format!(
                "{} is claimed by more than one backend: {}. Remove or narrow all but one",
                probe.executable_name,
                who.join(" and ")
            )));
        }
        let Some((b, g, evidence)) = claims.pop() else {
            let info = EngineInfo {
                engine: engine.engine,
                label: engine::label(engine.engine).to_string(),
                supported: false,
                backend: "none".to_string(),
                profile: None,
                plugin: None,
                stereo: false,
                packaged: false,
                vr_full_size: false,
            };
            return Ok(Identity { engine, info, dll: None });
        };
        if g.detector.is_none() {
            engine.confidence = Confidence::High;
        }
        engine.evidence.extend(evidence);
        let backend = match g.about.as_ref().or(b.about.as_ref()) {
            Some(about) => format!("{}: {about}", b.label),
            None => b.label.clone(),
        };
        let profile = profiled::find(&b.profiles, probe, list, process)?;
        let mut dll = if probe.x86 { b.dll_x86.clone() } else { b.dll.clone() };
        let backend = if dll.is_none() {
            format!("{backend} (no {} build of it)", if probe.x86 { "32-bit" } else { "64-bit" })
        } else if b.needs_profile && profile == Profiled::Untested {
            dll = None;
            format!("{backend} (it needs a profile, and none names this game)")
        } else {
            backend
        };
        let plugin = match &profile {
            Profiled::Named { game, .. } if b.name == crate::scs::BACKEND => Some(format!("{}/{game}", b.name)),
            _ => None,
        };
        let stereo_off = matches!(&profile, Profiled::Named { path, .. } if b.profiles.iter().any(|p| p.path == *path && p.stereo_off));
        let stereo = g.stereo.unwrap_or(b.stereo) && dll.is_some() && !stereo_off;
        let info = EngineInfo { engine: engine.engine, label: g.label.clone(), supported: dll.is_some(), backend, profile: Some(profile), plugin, stereo, packaged: false, vr_full_size: g.vr_full_size };
        Ok(Identity { engine, info, dll })
    }
}

/// The backend in `folder` with the games its manifest and its `manifest.prerelease.toml`
/// claim, or the problem that stops it loading.
fn read_claims(folder: &Path) -> Result<Backend, String> {
    let manifest = folder.join(MANIFEST_NAME);
    let text = std::fs::read_to_string(&manifest).map_err(|e| match e.kind() {
        std::io::ErrorKind::NotFound => format!("{} has no {MANIFEST_NAME}", folder.display()),
        _ => format!("{}: {e}", manifest.display()),
    })?;
    let name = folder.file_name().expect("a listed folder has a name").to_string_lossy().into_owned();
    let mut b = parse(&name, &manifest, &text).map_err(|e| format!("{}: {e}", manifest.display()))?;
    let prerelease = folder.join(PRERELEASE_GAMES_NAME);
    match std::fs::read_to_string(&prerelease) {
        Ok(text) => add_prerelease_games(&mut b, &text).map_err(|e| format!("{}: {e}", prerelease.display()))?,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(format!("{}: {e}", prerelease.display())),
    }
    if b.games.is_empty() {
        return Err(format!(
            "{}: claims no games; add a [[game]] table, or for a backend whose games are all pre-release, its {PRERELEASE_GAMES_NAME} from headstart-prerelease",
            manifest.display()
        ));
    }
    Ok(b)
}

/// The backend in `folder`: its manifest, its profiles, and whether the DLLs it names are
/// there. Each problem found goes on `problems`. `None` when its manifest does not read.
fn load_backend(folder: &Path, problems: &mut Vec<String>) -> Option<Backend> {
    let mut b = match read_claims(folder) {
        Ok(b) => b,
        Err(e) => {
            problems.push(e);
            return None;
        }
    };
    let manifest = folder.join(MANIFEST_NAME);
    match catalog::read_profiles(&folder.join(PROFILES_DIR)) {
        Ok(p) => b.profiles = p,
        Err(e) => problems.push(e.to_string()),
    }
    // The Unity Mono backend's C# reader has no anti-cheat check, so a start
    // without anti-cheat is never offered for it.
    if !GUARDED_BACKENDS.contains(&b.name.as_str()) {
        for g in b.profiles.iter().filter(|g| g.no_anticheat.is_some()) {
            problems.push(format!(
                "{}: [game.no_anticheat] is for a backend that checks for running anti-cheat itself, and {} does not",
                g.path.display(),
                b.name
            ));
        }
        b.profiles.retain(|g| g.no_anticheat.is_none());
    }
    for dll in b.dlls() {
        if !dll.is_file() {
            problems.push(format!("{}: the DLL it names is missing: {}", manifest.display(), dll.display()));
        }
    }
    Some(b)
}

fn conflicts(list: &[Backend]) -> Vec<String> {
    let mut out = Vec::new();
    for (i, a) in list.iter().enumerate() {
        for b in &list[i + 1..] {
            for ga in &a.games {
                if b.games.iter().any(|gb| ga.same_conditions(gb)) {
                    out.push(format!(
                        "{} and {} both claim the same games ({}); only one backend may",
                        a.manifest.display(),
                        b.manifest.display(),
                        ga.label
                    ));
                }
            }
            for da in a.dll_names() {
                if b.dll_names().any(|db| db.eq_ignore_ascii_case(&da)) {
                    out.push(format!(
                        "{} and {} both name a DLL called {da}; HeadStart tells backends apart by DLL name, so each needs its own",
                        a.manifest.display(),
                        b.manifest.display()
                    ));
                }
            }
        }
    }
    out
}

/// The evidence for `g` when every condition it gives holds.
fn matches(g: &Game, probe: &Probe, engine: &EngineMatch, list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> Result<Option<Vec<String>>, Error> {
    let mut evidence = Vec::new();
    if let Some(d) = g.detector {
        if engine.engine != d {
            return Ok(None);
        }
    }
    if !g.exe.is_empty() {
        let Some(p) = g.exe.iter().find(|p| glob(p, &probe.executable_name)) else { return Ok(None) };
        evidence.push(format!("executable '{}' matches '{p}'", probe.executable_name));
    }
    if !g.modules.is_empty() {
        let found = g.modules.iter().find_map(|p| probe.module_names.iter().find(|m| glob(p, m)).map(|m| (p, m)));
        let Some((p, m)) = found else { return Ok(None) };
        evidence.push(format!("module '{m}' matches '{p}'"));
    }
    for (patterns, value, what) in [
        (&g.product, &probe.product_name, "product name"),
        (&g.company, &probe.company_name, "company name"),
        (&g.description, &probe.file_description, "file description"),
    ] {
        if patterns.is_empty() {
            continue;
        }
        let Some(v) = value else { return Ok(None) };
        let Some(p) = patterns.iter().find(|p| glob(p, v)) else { return Ok(None) };
        evidence.push(format!("{what} '{v}' matches '{p}'"));
    }
    if !g.files.is_empty() {
        let Some(exe_dir) = probe.executable_directory.as_deref() else { return Ok(None) };
        let mut found = None;
        for f in &g.files {
            let (ups, names) = split_files_path(f).expect("files paths are checked when the manifest is read");
            let Some(dir) = Path::new(exe_dir).ancestors().nth(ups) else { continue };
            if let Some(path) = find_path(dir, &names, list)? {
                found = Some((f, path));
                break;
            }
        }
        let Some((f, path)) = found else { return Ok(None) };
        evidence.push(format!("'{f}' found at {}", path.display()));
    }
    Ok(Some(evidence))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::profiled::tests::NoProcess;
    use std::collections::BTreeMap;

    #[test]
    fn every_native_backend_headstart_loads_but_unity_is_guarded() {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        let mut names = Vec::new();
        for e in std::fs::read_dir(&native).unwrap() {
            let Ok(text) = std::fs::read_to_string(e.unwrap().path().join(MANIFEST_NAME)) else { continue };
            let name = toml::from_str::<toml::Table>(&text).unwrap()["name"].as_str().unwrap().to_string();
            // A plugin the game loads itself has no start for HeadStart to guard.
            if name != "unity" && name != crate::scs::BACKEND {
                names.push(name);
            }
        }
        names.sort();
        assert_eq!(GUARDED_BACKENDS, names.iter().map(String::as_str).collect::<Vec<_>>());
    }

    #[test]
    fn every_shipped_profile_s_exe_is_claimed_by_its_backend() {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        let mut missing = Vec::new();
        for e in std::fs::read_dir(&native).unwrap() {
            let folder = e.unwrap().path();
            let manifest = folder.join(MANIFEST_NAME);
            let Ok(text) = std::fs::read_to_string(&manifest) else { continue };
            // native/ folders are not always named as the backend is when installed (re holds re-engine).
            let name = toml::from_str::<toml::Table>(&text).unwrap()["name"].as_str().unwrap().to_string();
            let released = parse(&name, &manifest, &text).unwrap();
            let dir = folder.file_name().unwrap().to_string_lossy().into_owned();
            // A released profile is claimed by the public manifest alone, which is all a release
            // build has; a pre-release one by it and headstart-prerelease's [[game]] tables.
            let mut checks = vec![(released.clone(), folder.join(PROFILES_DIR), manifest.display().to_string())];
            if let Some(private) = crate::shipped::prerelease_native() {
                let mut all = released;
                let games = private.join(&dir).join(PRERELEASE_GAMES_NAME);
                if let Ok(text) = std::fs::read_to_string(&games) {
                    add_prerelease_games(&mut all, &text).unwrap_or_else(|e| panic!("{}: {e}", games.display()));
                }
                let claims = format!("{} or {}", manifest.display(), games.display());
                checks.push((all, private.join(&dir).join(PROFILES_DIR), claims));
            }
            for (b, profiles, claims) in checks {
                // A rule with no exe (a detector or a module) can claim any exe, so only
                // backends that pick their games by exe name alone are held to this.
                if b.games.iter().any(|g| g.exe.is_empty()) || !profiles.is_dir() {
                    continue;
                }
                for p in catalog::read_profiles(&profiles).unwrap() {
                    for exe in &p.exes {
                        if !b.games.iter().any(|g| g.exe.iter().any(|pat| glob(pat, exe))) {
                            missing.push(format!("{} names {exe}, which no [[game]] in {claims} claims", p.path.display()));
                        }
                    }
                }
            }
        }
        assert!(missing.is_empty(), "HeadStart never offers these games, since their backend does not claim them:
{}", missing.join("
"));
    }

    fn manifest_at(folder: &str) -> PathBuf {
        PathBuf::from(format!(r"C:\Headstart\backend\{folder}\manifest.toml"))
    }

    fn parse_ok(folder: &str, text: &str) -> Backend {
        parse(folder, &manifest_at(folder), text).unwrap()
    }

    fn parse_err(folder: &str, text: &str) -> String {
        parse(folder, &manifest_at(folder), text).unwrap_err()
    }

    const UNREAL: &str = r#"
name = "unreal"
label = "Unreal backend"
dll = "UniversalHeadTracking.Unreal.dll"

[[game]]
detector = "unreal-engine"
about = "reflection"

[[game]]
detector = "unreal-engine-3"
"#;

    const ONE_OFF: &str = r#"
name = "oneoff"
label = "One-off backend"
about = "a single game"
dll = "OneOff.dll"
dll_x86 = "x86/OneOff.dll"

[[game]]
label = "Example Game"
exe = ["Example*.exe"]
files = ["../Data/*.pak"]
"#;

    #[cfg(windows)]
    #[test]
    fn reads_a_manifest_with_detectors() {
        let b = parse_ok("unreal", UNREAL);
        assert_eq!(b.name, "unreal");
        assert_eq!(b.dll, Some(PathBuf::from(r"C:\Headstart\backend\unreal\UniversalHeadTracking.Unreal.dll")));
        assert_eq!(b.dll_x86, None);
        assert_eq!(b.games.len(), 2);
        assert_eq!(b.games[0].detector, Some(GameEngine::UnrealEngine));
        assert_eq!(b.games[0].label, "Unreal Engine 4/5");
        assert_eq!(b.games[1].detector, Some(GameEngine::UnrealEngine3));
        assert_eq!(b.games[1].label, "Unreal Engine 3");
    }

    #[cfg(windows)]
    #[test]
    fn reads_declarative_rules_and_an_x86_dll() {
        let b = parse_ok("oneoff", ONE_OFF);
        assert_eq!(b.dll_x86, Some(PathBuf::from(r"C:\Headstart\backend\oneoff\x86/OneOff.dll")));
        assert_eq!(b.games[0].label, "Example Game");
        assert_eq!(b.games[0].exe, vec!["Example*.exe".to_string()]);
    }

    #[test]
    fn malformed_manifests_say_what_is_wrong() {
        assert!(parse_err("unreal", "name = ").contains("line 1"));
        assert!(parse_err("x", UNREAL).contains("name is 'unreal', but the folder is 'x'"));
        assert!(parse_err("unreal", &UNREAL.replace("unreal-engine-3", "frostbite")).contains("detector 'frostbite'"));
        assert!(parse_err("unreal", &format!("{UNREAL}\nextra = 1\n")).contains("extra"));
        assert!(parse_err("u", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nlabel = \"G\"\n").contains("no conditions"));
        assert!(parse_err("u", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nexe = [\"g.exe\"]\n").contains("needs a label"));
        assert!(parse_err("u", "name = \"u\"\nlabel = \"U\"\ndll = \"../u.dll\"\n[[game]]\nexe = [\"g.exe\"]\nlabel = \"G\"\n")
            .contains("inside the backend's folder"));
        assert!(parse_err("u", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nlabel = \"G\"\nfiles = [\"a/../b\"]\n")
            .contains("not a path from the executable's folder"));
        assert!(parse_err("u", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nlabel = \"G\"\nexe = \"g.exe\"\n").contains("sequence"));
    }

    /// A backend whose games are all pre-release claims none in its own manifest, and a release
    /// build would refuse it, so its bundle resources are in tauri.prerelease.conf.json, which
    /// only the debug build reads (scripts/prerelease.mjs); every other backend's are in
    /// tauri.conf.json.
    #[test]
    fn the_shipped_manifests_parse() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let mut shipped = Vec::new();
        for (conf_name, released) in [("tauri.conf.json", true), ("tauri.prerelease.conf.json", false)] {
            let conf: serde_json::Value =
                serde_json::from_str(&std::fs::read_to_string(root.join("src-tauri").join(conf_name)).unwrap()).unwrap();
            let resources = conf["bundle"]["resources"].as_object().unwrap_or_else(|| panic!("{conf_name} bundle.resources is a map"));
            for (source, installed) in resources {
                let Some(dir) = source.strip_prefix("../native/").and_then(|s| s.strip_suffix("/manifest.toml")) else { continue };
                let installed = installed.as_str().unwrap();
                // Headstart matches a manifest's name against the folder it is installed in, which can differ from its source folder.
                let folder = installed.strip_prefix("backend/").and_then(|s| s.strip_suffix("/manifest.toml")).unwrap();
                let path = root.join("native").join(dir).join(MANIFEST_NAME);
                let text = std::fs::read_to_string(&path).unwrap();
                let mut backend = parse(folder, &path, &text).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
                if released {
                    assert!(
                        !backend.games.is_empty(),
                        "native/{dir}/manifest.toml claims no games, so a release build would refuse it: its games are all \
                         pre-release, and its bundle resources go in tauri.prerelease.conf.json"
                    );
                } else {
                    assert!(
                        backend.games.is_empty(),
                        "native/{dir}/manifest.toml claims a released game, so its bundle resources go in tauri.conf.json"
                    );
                    if let Some(private) = crate::shipped::prerelease_native() {
                        let games = private.join(dir).join(PRERELEASE_GAMES_NAME);
                        let text = std::fs::read_to_string(&games).unwrap_or_else(|e| {
                            panic!("{}: {e}; a backend with no released game has its pre-release games' [[game]] tables there", games.display())
                        });
                        add_prerelease_games(&mut backend, &text).unwrap_or_else(|e| panic!("{}: {e}", games.display()));
                    }
                }
                for dll in backend.dlls() {
                    let name = dll.file_name().unwrap().to_str().unwrap();
                    let want = format!("backend/{folder}/{name}");
                    assert!(
                        resources.values().any(|v| v.as_str() == Some(want.as_str())),
                        "native/{dir}/manifest.toml names {name}, which {conf_name}'s bundle resources do not install as {want}"
                    );
                }
                assert!(!shipped.contains(&dir.to_string()), "native/{dir}/manifest.toml is in both tauri.conf.json and tauri.prerelease.conf.json");
                shipped.push(dir.to_string());
            }
        }
        for entry in std::fs::read_dir(root.join("native")).unwrap() {
            let entry = entry.unwrap();
            if entry.path().join(MANIFEST_NAME).is_file() {
                let dir = entry.file_name().into_string().unwrap();
                assert!(shipped.contains(&dir), "native/{dir}/manifest.toml is in neither tauri.conf.json's bundle resources nor tauri.prerelease.conf.json's");
            }
        }
    }

    #[test]
    fn the_id_tech_5_manifest_claims_its_executables_beside_a_virtualtextures_folder() {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/idtech5").join(MANIFEST_NAME);
        let idtech5 = parse_ok("idtech5", &std::fs::read_to_string(path).unwrap());
        let set = Backends { list: vec![idtech5] };
        let wolf = fake_fs(&[(r"C:\Games\Example\Bin", &[("base", true), ("virtualtextures", true), ("bink2w64.dll", false)])]);
        let id = set.identify_with(&probe("WolfNewOrder_x64.exe"), &wolf, &NoProcess).unwrap();
        assert!(id.info.supported);
        assert_eq!(id.info.label, "id Tech 5");
        let only_base = fake_fs(&[(r"C:\Games\Example\Bin", &[("base", true)])]);
        assert!(!set.identify_with(&probe("WolfNewOrder_x64.exe"), &only_base, &NoProcess).unwrap().info.supported);
        assert!(!set.identify_with(&probe("DOOMx64.exe"), &wolf, &NoProcess).unwrap().info.supported);
    }

    /// BioShock 2's multiplayer exe has the story's name and joins VAC servers.
    #[test]
    fn the_unreal_2_manifest_claims_bioshock_2_s_story_and_not_its_multiplayer() {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/unreal2").join(MANIFEST_NAME);
        let set = Backends { list: vec![parse_ok("unreal2", &std::fs::read_to_string(path).unwrap())] };
        let exe = Probe { x86: true, ..probe("Bioshock2.exe") };
        let story = fake_fs(&[(r"C:\Games\Example\Bin", &[("Core.U", false), ("Engine.U", false), ("ShockAI.U", false)])]);
        assert!(set.identify_with(&exe, &story, &NoProcess).unwrap().info.supported);
        let multiplayer = fake_fs(&[(r"C:\Games\Example\Bin", &[("Core.U", false), ("Engine.U", false), ("ShockMPGame.ini", false)])]);
        assert!(!set.identify_with(&exe, &multiplayer, &NoProcess).unwrap().info.supported);
    }

    #[test]
    fn globs() {
        assert!(glob("*-Win64-Shipping.exe", "FSD-win64-shipping.EXE"));
        assert!(glob("Game?.exe", "Game2.exe"));
        assert!(!glob("Game?.exe", "Game.exe"));
        assert!(glob("*", ""));
        assert!(glob("a*b*c", "aXXbYYc"));
        assert!(!glob("a*b*c", "aXXbYY"));
        assert!(glob("Minecraft.Windows.exe", "minecraft.windows.exe"));
        assert!(!glob("Minecraft.Windows.exe", "minecraft.windows.exe.bak"));
        assert!(!glob("Minecraft.Windows.exe", "minecraft.windows"));
        assert!(glob("\u{c9}toile.exe", "\u{e9}toile.EXE"));
        assert!(glob("", "") && !glob("", "a"));
    }

    fn backends(manifests: &[(&str, &str)]) -> Backends {
        Backends { list: manifests.iter().map(|(f, t)| parse_ok(f, t)).collect() }
    }

    #[cfg(windows)]
    #[test]
    fn a_game_the_catalog_has_a_package_for_is_claimed_by_the_package_s_backend() {
        let java = parse_ok(
            "java",
            "name = \"java\"\nlabel = \"Java backend\"\ndll = \"UniversalHeadTracking.Java.dll\"\nneeds_profile = true\n[[game]]\nlabel = \"Java\"\nexe = [\"java.exe\"]\nmodules = [\"jvm.dll\"]\n",
        );
        let set = Backends { list: vec![java] };
        let catalog = crate::package::Catalog::parse(&crate::package::tests::catalog_json(1)).unwrap();
        let pz = probe("ProjectZomboid64.exe");
        let claimed = set.identify_with(&pz, &fake_fs(&[]), &NoProcess).unwrap();
        assert!(!claimed.info.supported, "no backend's own rules claim the game");
        let (id, entry) = set.claim_package(claimed.clone(), &pz, Some(&catalog)).unwrap();
        assert_eq!(entry.unwrap().id, "zomboid");
        assert_eq!(id.dll, Some(PathBuf::from(r"C:\Headstart\backend\java\UniversalHeadTracking.Java.dll")));
        assert!(id.info.supported && id.info.backend.contains("Zomboid Head Tracking"), "{:?}", id.info);
        assert!(id.info.packaged && !id.info.stereo && !claimed.info.packaged, "what it draws is the package's to say");
        assert!(id.info.vr_full_size && !claimed.info.vr_full_size, "no package's game has been tried at other sizes");
        assert!(matches!(&id.info.profile, Some(Profiled::Named { game, refused_anticheat: None, .. }) if game == "Project Zomboid"));
        assert_eq!(set.claim_package(claimed.clone(), &pz, None).unwrap(), (claimed, None));

        let none = Backends { list: Vec::new() };
        let claimed = none.identify_with(&pz, &fake_fs(&[]), &NoProcess).unwrap();
        let (id, entry) = none.claim_package(claimed, &pz, Some(&catalog)).unwrap();
        assert!(entry.is_some() && id.dll.is_none() && !id.info.supported, "{:?}", id.info);
        assert!(id.info.backend.contains("this HeadStart has none"), "{}", id.info.backend);
    }

    fn probe(exe: &str) -> Probe {
        Probe { executable_name: exe.into(), executable_directory: Some(r"C:\Games\Example\Bin".into()), ..Probe::default() }
    }

    fn fake_fs(tree: &[(&str, &[(&str, bool)])]) -> impl Fn(&Path) -> Result<Vec<Entry>, Error> {
        let map: BTreeMap<PathBuf, Vec<Entry>> = tree
            .iter()
            .map(|(dir, entries)| (PathBuf::from(dir), entries.iter().map(|(n, d)| Entry { name: n.to_string(), is_dir: *d }).collect()))
            .collect();
        move |p: &Path| Ok(map.get(p).cloned().unwrap_or_default())
    }

    #[test]
    fn a_folder_is_listed_once_however_often_it_is_asked_for() {
        let fs = fake_fs(&[(r"C:\Games\Example", &[("bin", true)])]);
        let asked = RefCell::new(Vec::new());
        let counted = |p: &Path| {
            asked.borrow_mut().push(p.to_path_buf());
            fs(p)
        };
        let list = listed_once(&counted);
        let first = list(Path::new(r"C:\Games\Example")).unwrap();
        assert_eq!(first, vec![Entry { name: "bin".into(), is_dir: true }]);
        assert_eq!(list(Path::new(r"C:\Games\Example")).unwrap(), first);
        assert!(list(Path::new(r"C:\Games\Other")).unwrap().is_empty());
        assert_eq!(*asked.borrow(), [PathBuf::from(r"C:\Games\Example"), PathBuf::from(r"C:\Games\Other")]);
    }

    #[cfg(windows)]
    #[test]
    fn a_detector_rule_claims_what_the_detector_finds() {
        let set = backends(&[("unreal", UNREAL), ("oneoff", ONE_OFF)]);
        let id = set.identify_with(&probe("FSD-Win64-Shipping.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(id.info.supported);
        assert_eq!(id.info.label, "Unreal Engine 4/5");
        assert_eq!(id.info.backend, "Unreal backend: reflection");
        assert_eq!(id.dll, Some(PathBuf::from(r"C:\Headstart\backend\unreal\UniversalHeadTracking.Unreal.dll")));
    }

    #[cfg(windows)]
    #[test]
    fn a_declarative_rule_needs_every_condition() {
        let set = backends(&[("unreal", UNREAL), ("oneoff", ONE_OFF)]);
        let none = set.identify_with(&probe("Example.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(!none.info.supported);
        assert_eq!(none.info.backend, "none");
        assert_eq!(none.dll, None);

        let fs = fake_fs(&[(r"C:\Games\Example", &[("Data", true)]), (r"C:\Games\Example\Data", &[("base.pak", false)])]);
        let id = set.identify_with(&probe("Example.exe"), &fs, &NoProcess).unwrap();
        assert!(id.info.supported);
        assert_eq!(id.info.label, "Example Game");
        assert_eq!(id.info.backend, "One-off backend: a single game");
        assert_eq!(id.engine.engine, GameEngine::Unknown);
        assert_eq!(id.engine.confidence, Confidence::High);
        assert_eq!(id.engine.evidence.len(), 2);
        assert_eq!(id.dll, Some(PathBuf::from(r"C:\Headstart\backend\oneoff\OneOff.dll")));

        assert!(!set.identify_with(&probe("Other.exe"), &fs, &NoProcess).unwrap().info.supported);

        // A 32-bit game gets the x86 DLL.
        let x86 = set.identify_with(&Probe { x86: true, ..probe("Example.exe") }, &fs, &NoProcess).unwrap();
        assert!(x86.info.supported);
        assert_eq!(x86.dll, Some(PathBuf::from(r"C:\Headstart\backend\oneoff\x86/OneOff.dll")));
    }

    #[cfg(windows)]
    #[test]
    fn a_backend_may_be_32_bit_only() {
        let b = parse_ok("src", "name = \"src\"\nlabel = \"Source\"\ndll_x86 = \"Src.dll\"\n[[game]]\nlabel = \"HL2\"\nexe = [\"hl2.exe\"]\n");
        assert_eq!(b.dll, None);
        assert_eq!(b.dll_x86, Some(PathBuf::from(r"C:\Headstart\backend\src\Src.dll")));
        let set = backends(&[("src", "name = \"src\"\nlabel = \"Source\"\ndll_x86 = \"Src.dll\"\n[[game]]\nlabel = \"HL2\"\nexe = [\"hl2.exe\"]\n")]);
        let on32 = set.identify_with(&Probe { x86: true, ..probe("hl2.exe") }, &fake_fs(&[]), &NoProcess).unwrap();
        assert!(on32.info.supported && on32.dll.is_some());
        // The same game as a 64-bit build is claimed, but there is nothing to load into it.
        let on64 = set.identify_with(&probe("hl2.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(!on64.info.supported && on64.dll.is_none());
        assert_eq!(on64.info.backend, "Source (no 64-bit build of it)");
        assert!(parse_err("n", "name = \"n\"\nlabel = \"N\"\n[[game]]\nlabel = \"G\"\nexe = [\"g.exe\"]\n").contains("names no DLL"));
    }

    #[cfg(windows)]
    #[test]
    fn files_rules_only_walk_into_folders() {
        let set = backends(&[(
            "g",
            "name = \"g\"\nlabel = \"G\"\ndll = \"g.dll\"\n[[game]]\nlabel = \"G\"\nfiles = [\"Content/Paks\"]\n",
        )]);
        let as_file = fake_fs(&[(r"C:\Games\Example\Bin", &[("Content", false)])]);
        assert!(!set.identify_with(&probe("a.exe"), &as_file, &NoProcess).unwrap().info.supported);
        let as_dir = fake_fs(&[(r"C:\Games\Example\Bin", &[("Content", true)]), (r"C:\Games\Example\Bin\Content", &[("Paks", true)])]);
        assert!(set.identify_with(&probe("a.exe"), &as_dir, &NoProcess).unwrap().info.supported);
    }

    #[test]
    fn modules_and_version_info() {
        let set = backends(&[(
            "g",
            "name = \"g\"\nlabel = \"G\"\ndll = \"g.dll\"\n[[game]]\nlabel = \"G\"\nmodules = [\"lwjgl*.dll\"]\nproduct = [\"*Example*\"]\n",
        )]);
        let mut p = probe("javaw.exe");
        p.module_names = vec!["lwjgl64.dll".into()];
        assert!(!set.identify_with(&p, &fake_fs(&[]), &NoProcess).unwrap().info.supported);
        p.product_name = Some("The Example Game".into());
        let id = set.identify_with(&p, &fake_fs(&[]), &NoProcess).unwrap();
        assert!(id.info.supported);
        assert_eq!(
            id.engine.evidence,
            vec!["module 'lwjgl64.dll' matches 'lwjgl*.dll'".to_string(), "product name 'The Example Game' matches '*Example*'".to_string()]
        );
    }

    fn profile(name: &str, exe: &str) -> CatalogGame {
        CatalogGame { name: name.into(), exes: vec![exe.into()], ..CatalogGame::default() }
    }

    #[test]
    fn says_whether_a_profile_names_the_claimed_game() {
        let mut set = backends(&[("unreal", UNREAL)]);
        set.list[0].profiles.push(profile("Deep Rock Galactic", "FSD-Win64-Shipping.exe"));
        let drg = set.identify_with(&probe("FSD-Win64-Shipping.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert_eq!(drg.info.profile, Some(Profiled::Named { game: "Deep Rock Galactic".into(), path: std::path::PathBuf::new(), refused_anticheat: None, manual_anticheat: None, starts_without_anticheat: false, seated: false, prerelease: None, online_warning: None }));
        let abzu = set.identify_with(&probe("Abzu-Win64-Shipping.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(abzu.info.supported, "an engine-wide claim offers the backend to a game no profile names");
        assert_eq!(abzu.info.profile, Some(Profiled::Untested));
        let none = set.identify_with(&probe("notepad.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert_eq!(none.info.profile, None);
    }

    #[test]
    fn a_game_that_loads_the_plugin_itself_carries_its_key() {
        let game = &crate::scs::GAMES[0];
        let text = |name: &str| format!("name = \"{name}\"\nlabel = \"P\"\ndll = \"p.dll\"\nneeds_profile = true\n[[game]]\nlabel = \"P\"\nexe = [\"{}\"]\n", game.exe);
        for (backend, key) in [(crate::scs::BACKEND, Some(format!("prism3d/{}", game.name()))), ("unreal", None)] {
            let mut set = backends(&[(backend, &text(backend))]);
            set.list[0].profiles.push(profile(game.name(), game.exe));
            let found = set.identify_with(&probe(game.exe), &fake_fs(&[]), &NoProcess).unwrap();
            assert_eq!(found.info.plugin, key);
        }
    }

    #[test]
    fn a_backend_that_needs_a_profile_is_not_offered_a_game_without_one() {
        let text = "name = \"j\"\nlabel = \"Java\"\ndll = \"j.dll\"\nneeds_profile = true\n[[game]]\nlabel = \"Java\"\nexe = [\"javaw.exe\", \"x.exe\"]\n";
        let mut set = backends(&[("j", text)]);
        set.list[0].profiles.push(profile("X", "x.exe"));
        let x = set.identify_with(&probe("x.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(x.info.supported && x.dll.is_some());
        let other = set.identify_with(&probe("javaw.exe"), &fake_fs(&[]), &NoProcess).unwrap();
        assert!(!other.info.supported && other.dll.is_none());
        assert_eq!(other.info.backend, "Java (it needs a profile, and none names this game)");
        assert_eq!(other.info.profile, Some(Profiled::Untested));
    }

    #[test]
    fn says_whether_3d_works_in_a_game() {
        let works = |manifest: &str, profiles: Vec<CatalogGame>, process: &Probe| {
            let mut set = backends(&[("g", manifest)]);
            set.list[0].profiles = profiles;
            set.identify_with(process, &fake_fs(&[]), &NoProcess).unwrap().info.stereo
        };
        let manifest = |keys: &str| format!("name = \"g\"\nlabel = \"G\"\ndll = \"g.dll\"\n{keys}[[game]]\nlabel = \"G\"\nexe = [\"Example*.exe\"]\n");
        let in_3d = manifest("stereo = true\n");
        let example = probe("Example.exe");
        assert!(!works(&manifest(""), vec![], &example), "a backend that does not say so does not draw 3D");
        assert!(works(&in_3d, vec![], &example));
        assert!(!works(&in_3d, vec![], &probe("Other.exe")), "no backend claims it");
        assert!(!works(&in_3d, vec![], &Probe { x86: true, ..probe("Example.exe") }), "no DLL to load into it");
        let refuses = CatalogGame { stereo_off: true, path: PathBuf::from("Example2.toml"), ..profile("Two", "Example2.exe") };
        let both = vec![CatalogGame { path: PathBuf::from("Example.toml"), ..profile("One", "Example.exe") }, refuses];
        assert!(works(&in_3d, both.clone(), &example));
        assert!(!works(&in_3d, both, &probe("Example2.exe")), "its profile turns 3D off");
        let one_not = format!("{in_3d}stereo = false\n[[game]]\nlabel = \"H\"\nexe = [\"Other.exe\"]\n");
        assert!(!works(&one_not, vec![], &example), "games its [[game]] table says it of");
        assert!(works(&one_not, vec![], &probe("Other.exe")), "the backend's others");
    }

    #[test]
    fn a_manifest_says_which_games_keep_their_eyes_at_the_headsets_size() {
        let kept = |key: &str| {
            let set = backends(&[("g", &format!("name = \"g\"\nlabel = \"G\"\ndll = \"g.dll\"\n[[game]]\nlabel = \"G\"\nexe = [\"Example.exe\"]\n{key}"))]);
            set.identify_with(&probe("Example.exe"), &fake_fs(&[]), &NoProcess).unwrap().info.vr_full_size
        };
        assert!(!kept(""));
        assert!(kept("vr_full_size = true\n"));
    }

    #[test]
    fn a_manifest_says_what_the_games_of_a_package_were_seen_in() {
        let read = |table: &str| parse("java", Path::new("manifest.toml"), &format!("name = \"java\"\nlabel = \"Java\"\ndll = \"a.dll\"\n{table}")).map(|b| b.packages);
        assert_eq!(read(""), Ok(vec![]));
        assert_eq!(read("[[package]]\nid = \"zomboid\"\nseen_in = [\"vr\"]\n"), Ok(vec![PackageSeen { id: "zomboid".into(), seen_in: vec![SeenIn::Vr], dev_seen_in: None }]));
        assert!(read("[[package]]\nid = \"zomboid\"\n").unwrap_err().contains("seen_in"));
        assert!(read("[[package]]\nid = \"zomboid\"\nseen_in = [\"hologram\"]\n").is_err());
    }

    #[test]
    fn the_unity_unreal_and_source_backends_draw_3d() {
        for name in ["unity", "unreal", "source"] {
            let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native").join(name);
            let text = std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap();
            let backend = parse(name, &folder.join(MANIFEST_NAME), &text).unwrap();
            assert!(backend.stereo, "{name}");
            for g in &backend.games {
                assert_eq!(g.stereo, (g.detector == Some(GameEngine::UnrealEngine3)).then_some(false), "{name}: {}", g.label);
            }
        }
    }

    #[test]
    fn of_the_saber_games_all_but_mudrunner_have_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/saber");
        let backend = parse("saber", &folder.join(MANIFEST_NAME), &std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap()).unwrap();
        for g in &backend.games {
            assert_eq!(g.stereo.unwrap_or(backend.stereo), g.exe != ["MudRunner.exe"], "{}", g.label);
        }
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        let seen: Vec<_> = set.iter().filter(|p| !p.seen_in.is_empty()).map(|p| p.name.as_str()).collect();
        assert_eq!(seen, ["SnowRunner"]);
        assert!(set.iter().filter(|p| !p.seen_in.is_empty()).all(|p| p.seen_in == [SeenIn::Stereo, SeenIn::Vr]));
    }

    #[test]
    fn of_the_source_games_only_garrys_mod_and_portal_with_rtx_are_not_listed_in_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/source");
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        for p in &set {
            let seen = !["Garry's Mod", "Portal with RTX"].contains(&p.name.as_str());
            assert_eq!(p.seen_in, if seen { vec![SeenIn::Stereo, SeenIn::Vr] } else { vec![] }, "{}", p.name);
        }
        assert!(["The Stanley Parable", "Garry's Mod"].iter().all(|name| set.iter().any(|p| p.name == *name)));
    }

    #[test]
    fn cyberpunk_is_listed_as_seen_in_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/red");
        let backend = parse("red", &folder.join(MANIFEST_NAME), &std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap()).unwrap();
        assert!(backend.stereo);
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        assert_eq!(set.iter().map(|p| p.seen_in.as_slice()).collect::<Vec<_>>(), [[SeenIn::Stereo, SeenIn::Vr]]);
    }

    #[test]
    fn both_truck_simulators_are_listed_as_seen_in_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/prism3d");
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        for name in ["Euro Truck Simulator 2", "American Truck Simulator"] {
            let game = set.iter().find(|p| p.name == name).unwrap();
            assert!(!game.stereo_off && game.seen_in == [SeenIn::Stereo, SeenIn::Vr], "{name}");
        }
        let backend = parse("prism3d", &folder.join(MANIFEST_NAME), &std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap()).unwrap();
        assert!(backend.stereo);
    }

    #[test]
    fn of_the_cryengine_games_only_kingdom_come_deliverance_2_has_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/cry");
        let file = folder.join(MANIFEST_NAME);
        let text = std::fs::read_to_string(&file).unwrap();
        let backend = parse(text.parse::<toml::Table>().unwrap()["name"].as_str().unwrap(), &file, &text).unwrap();
        for g in &backend.games {
            assert_eq!(g.stereo.unwrap_or(backend.stereo), g.modules.iter().any(|m| m == "WHGame.dll"), "{:?}", g.modules);
        }
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        for p in &set {
            let is_2 = p.name == "Kingdom Come: Deliverance II";
            assert_eq!(p.stereo_off, !is_2, "{}", p.name);
            assert_eq!(p.seen_in, if is_2 { vec![SeenIn::Stereo, SeenIn::Vr] } else { vec![] }, "{}", p.name);
        }
        assert!(set.iter().any(|p| p.name == "Kingdom Come: Deliverance II"));
    }

    #[test]
    fn of_the_re_engine_games_only_resident_evil_7_3_and_2_draw_3d_and_only_2_is_listed() {
        const DRAWS: [&str; 3] = ["Resident Evil 7 biohazard", "Resident Evil 3", "Resident Evil 2"];
        const LISTED: [&str; 1] = ["Resident Evil 2"];
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/re");
        let backend = parse("re-engine", &folder.join(MANIFEST_NAME), &std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap()).unwrap();
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        for p in &set {
            // The first table that fits claims a game, and one with no exe fits every game of the engine.
            let game = backend.games.iter().find(|g| g.exe.is_empty() || g.exe.iter().any(|e| p.exes.contains(e))).unwrap();
            assert_eq!(game.stereo.unwrap_or(backend.stereo), DRAWS.contains(&p.name.as_str()), "{}", p.name);
            assert_eq!(p.seen_in, if LISTED.contains(&p.name.as_str()) { vec![SeenIn::Stereo, SeenIn::Vr] } else { vec![] }, "{}", p.name);
        }
        assert!(DRAWS.iter().all(|name| set.iter().any(|p| p.name == *name)));
    }

    #[test]
    fn of_the_creation_engine_games_skyrim_and_fallout_4_draw_3d() {
        let file = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/creation").join(MANIFEST_NAME);
        let backend = parse("creation", &file, &std::fs::read_to_string(&file).unwrap()).unwrap();
        let draws = |exe: &str| {
            let game = backend.games.iter().find(|g| g.exe.iter().any(|e| e == exe)).unwrap();
            game.stereo.unwrap_or(backend.stereo)
        };
        assert!(draws("SkyrimSE.exe") && draws("Fallout4.exe"));
        assert!(!draws("Starfield.exe"));
    }

    #[test]
    fn titanfall_2_is_listed_as_seen_in_3d_and_vr() {
        let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/respawn");
        let backend = parse("respawn", &folder.join(MANIFEST_NAME), &std::fs::read_to_string(folder.join(MANIFEST_NAME)).unwrap()).unwrap();
        assert!(backend.stereo);
        let set = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap();
        assert_eq!(set.iter().find(|p| p.name == "Titanfall 2").unwrap().seen_in, [SeenIn::Stereo, SeenIn::Vr]);
    }

    #[test]
    fn both_gamebryo_games_draw_3d() {
        let file = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/gamebryo").join(MANIFEST_NAME);
        let backend = parse("gamebryo", &file, &std::fs::read_to_string(&file).unwrap()).unwrap();
        let draws = |exe: &str| {
            let game = backend.games.iter().find(|g| g.exe.iter().any(|e| e == exe)).unwrap();
            game.stereo.unwrap_or(backend.stereo)
        };
        assert!(draws("FalloutNV.exe"));
        assert!(draws("Fallout3.exe"));
    }

    #[test]
    fn screencheat_and_dying_light_stay_out_of_the_3d_and_vr_lists() {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        for (backend, name) in [("unity", "Screencheat"), ("exported", "Dying Light")] {
            let profiles = catalog::read_profiles(&native.join(backend).join(PROFILES_DIR)).unwrap();
            let game = profiles.iter().find(|p| p.name == name).unwrap();
            assert!(game.seen_in.is_empty(), "{name}");
        }
    }

    #[test]
    fn only_the_first_dying_light_uses_the_chrome_stereo_renderer() {
        let file = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/exported").join(MANIFEST_NAME);
        let backend = parse("exported", &file, &std::fs::read_to_string(&file).unwrap()).unwrap();
        assert!(!backend.stereo);
        let stereo: Vec<_> = backend.games.iter().filter(|g| g.stereo == Some(true)).flat_map(|g| g.exe.iter().map(String::as_str)).collect();
        assert_eq!(stereo, ["DyingLightGame.exe"]);
    }

    #[test]
    fn a_shipped_profile_seen_in_3d_or_vr_is_of_a_backend_that_draws_them() {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        let mut marked = 0;
        for folder in std::fs::read_dir(&native).unwrap().map(|e| e.unwrap().path()).filter(|p| p.join(PROFILES_DIR).is_dir()) {
            let seen: Vec<_> = catalog::read_profiles(&folder.join(PROFILES_DIR)).unwrap().into_iter().filter(|p| !p.seen_in.is_empty()).collect();
            if seen.is_empty() {
                continue;
            }
            let file = folder.join(MANIFEST_NAME);
            let text = std::fs::read_to_string(&file).unwrap();
            // native/ folders are not always named as the backend is when installed (re holds re-engine).
            let name = text.parse::<toml::Table>().unwrap()["name"].as_str().unwrap().to_string();
            let backend = parse(&name, &file, &text).unwrap();
            for profile in &seen {
                let game = backend.games.iter().find(|g| g.exe.is_empty() || g.exe.iter().any(|e| profile.exes.contains(e)));
                let draws = game.and_then(|g| g.stereo).unwrap_or(backend.stereo);
                assert!(draws, "{name}: {} says what it was seen in", profile.name);
            }
            marked += seen.len();
        }
        assert!(marked > 0);
    }

    #[test]
    fn the_shipped_profiles_load_with_their_backends() {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        let unreal = native.join("unreal");
        let profiles = catalog::read_profiles(&unreal.join(PROFILES_DIR)).unwrap();
        assert!(profiles.iter().any(|p| p.exes.iter().any(|e| e.eq_ignore_ascii_case("FSD-Win64-Shipping.exe"))));
    }

    #[test]
    fn two_backends_claiming_one_game_is_an_error() {
        let set = backends(&[
            ("unreal", UNREAL),
            ("abzu", "name = \"abzu\"\nlabel = \"Abzu\"\ndll = \"abzu.dll\"\n[[game]]\nlabel = \"Abzu\"\nexe = [\"Abzu-*.exe\"]\n"),
        ]);
        let e = set.identify_with(&probe("Abzu-Win64-Shipping.exe"), &fake_fs(&[]), &NoProcess).unwrap_err().to_string();
        assert!(e.contains("claimed by more than one backend"), "{e}");
        assert!(e.contains("unreal (Unreal Engine 4/5)") && e.contains("abzu (Abzu)"), "{e}");
    }

    #[test]
    fn identical_claims_and_dll_names_conflict_at_load() {
        let same = backends(&[("unreal", UNREAL), ("other", &UNREAL.replace("\"unreal\"", "\"other\"").replace("Unreal.dll", "Other.dll"))]);
        let c = conflicts(&same.list);
        assert_eq!(c.len(), 2, "{c:?}");
        assert!(c[0].contains("both claim the same games (Unreal Engine 4/5)"));

        let dll = backends(&[("unreal", UNREAL), ("o", "name = \"o\"\nlabel = \"O\"\ndll = \"sub/UniversalHeadTracking.Unreal.dll\"\n[[game]]\nlabel = \"O\"\nexe = [\"o.exe\"]\n")]);
        let c = conflicts(&dll.list);
        assert_eq!(c.len(), 1);
        assert!(c[0].contains("both name a DLL called UniversalHeadTracking.Unreal.dll"));
    }

    #[test]
    fn knows_its_own_dlls() {
        let set = backends(&[("unreal", UNREAL), ("oneoff", ONE_OFF)]);
        assert!(set.any_loaded(&["kernel32.dll".into(), "universalheadtracking.unreal.dll".into()]));
        assert!(set.is_ours("OneOff.dll"));
        assert!(set.is_ours("UniversalHeadTracking.Pulled.dll"), "a game can have a backend loaded that a newer set does not have");
        assert!(!set.any_loaded(&["kernel32.dll".into()]));
    }

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(tag: &str) -> Self {
            let p = std::env::temp_dir().join(format!("headstart-manifest-{tag}-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&p);
            std::fs::create_dir_all(&p).unwrap();
            TempDir(p)
        }

        fn write(&self, rel: &str, text: &str) {
            let p = self.0.join(rel);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, text).unwrap();
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            std::fs::remove_dir_all(&self.0).unwrap();
        }
    }

    #[test]
    fn loads_every_folder_and_lists_every_problem() {
        let t = TempDir::new("load");
        t.write("unreal/manifest.toml", UNREAL);
        t.write("unreal/UniversalHeadTracking.Unreal.dll", "");
        t.write("stray.ini", "");
        let set = Backends::load(&t.0).unwrap();
        assert_eq!(set.list.len(), 1);

        t.write("nodll/manifest.toml", "name = \"nodll\"\nlabel = \"N\"\ndll = \"n.dll\"\n[[game]]\nlabel = \"N\"\nexe = [\"n.exe\"]\n");
        std::fs::create_dir_all(t.0.join("empty")).unwrap();
        t.write("broken/manifest.toml", "name = \"broken\"\nlabel = \"B\"\ndll = \"b.dll\"\n[[game]]\ndetector = \"source\"\n");
        let e = Backends::load(&t.0).unwrap_err().to_string();
        assert!(e.contains("detector 'source'"), "{e}");
        assert!(e.contains("empty has no manifest.toml"), "{e}");
        assert!(e.contains("the DLL it names is missing") && e.contains("n.dll"), "{e}");
    }

    #[test]
    fn a_start_without_anticheat_is_only_for_a_backend_that_checks_for_it() {
        let t = TempDir::new("noac");
        let start = "[game]\nname = \"G\"\nexe = \"G.exe\"\nanticheat = [\"eac\"]\n[game.no_anticheat]\nexe = \"G.exe\"\nskips = \"L.exe\"\nevidence = \"e\"\nonline = \"o\"\n";
        t.write("unreal/manifest.toml", UNREAL);
        t.write("unreal/UniversalHeadTracking.Unreal.dll", "");
        t.write("unreal/profiles/G.toml", start);
        assert!(Backends::load(&t.0).unwrap().list[0].profiles[0].no_anticheat.is_some());
        t.write("unity/manifest.toml", "name = \"unity\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nlabel = \"U\"\nexe = [\"u.exe\"]\n");
        t.write("unity/u.dll", "");
        t.write("unity/profiles/G.toml", start);
        let e = Backends::load(&t.0).unwrap_err().to_string();
        assert!(e.contains("is for a backend that checks for running anti-cheat itself, and unity does not"), "{e}");
    }

    #[test]
    fn a_backend_s_pre_release_games_come_from_beside_its_manifest() {
        let t = TempDir::new("prerelease");
        t.write("u/manifest.toml", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n");
        t.write("u/u.dll", "");
        let e = Backends::load(&t.0).unwrap_err().to_string();
        assert!(e.contains("claims no games"), "{e}");

        t.write("u/manifest.prerelease.toml", "[[game]]\nlabel = \"G\"\nexe = [\"g.exe\"]\n");
        let set = Backends::load(&t.0).unwrap();
        assert_eq!(set.list[0].games.iter().map(|g| g.label.as_str()).collect::<Vec<_>>(), ["G"]);

        t.write("u/manifest.toml", "name = \"u\"\nlabel = \"U\"\ndll = \"u.dll\"\n[[game]]\nlabel = \"F\"\nexe = [\"f.exe\"]\n");
        let set = Backends::load(&t.0).unwrap();
        assert_eq!(set.list[0].games.iter().map(|g| g.label.as_str()).collect::<Vec<_>>(), ["F", "G"]);

        t.write("u/manifest.prerelease.toml", "[[game]]\nexe = [\"g.exe\"]\n");
        let e = Backends::load(&t.0).unwrap_err().to_string();
        assert!(e.contains("manifest.prerelease.toml") && e.contains("[[game]] 1 needs a label"), "{e}");
        t.write("u/manifest.prerelease.toml", "name = \"u\"\n[[game]]\nlabel = \"G\"\nexe = [\"g.exe\"]\n");
        assert!(Backends::load(&t.0).unwrap_err().to_string().contains("unknown field `name`"));
        t.write("u/manifest.prerelease.toml", "game = []\n");
        assert!(Backends::load(&t.0).unwrap_err().to_string().contains("claims no games"));
    }

    #[test]
    fn an_empty_backends_folder_is_an_error() {
        let t = TempDir::new("empty");
        assert!(Backends::load(&t.0).unwrap_err().to_string().contains("there are no backends"));
    }

    #[test]
    fn a_missing_backends_folder_says_to_run_the_installer_again() {
        let t = TempDir::new("missing");
        let e = Backends::load(&t.0.join("Софт для игр").join("backend")).unwrap_err().to_string();
        assert!(e.contains("Софт для игр") && e.contains("is missing") && e.contains("installer again"), "{e}");
    }
}
