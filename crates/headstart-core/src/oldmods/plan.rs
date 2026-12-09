// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Which files beside a game belong to one of our old mods, and how each comes out: `find`
//! looks, and the `Found` it returns holds the steps `uninstall` carries out.

use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

use serde::Serialize;
use sha2::{Digest, Sha256};

use super::disk::{io, is_file, join, key, kind_of, no_link_between, sha256_file, system_dir_for, walk, within, Kind};
use super::records::{framework, read_state, receipts, Receipt, State};
use super::table::{table, Edit, JvmSite, Mod, Patch, Role, Table};
use crate::locale::Msg;
use crate::{msg, Error};

/// The mark a CameraUnlock head-tracking mod carries in its bytes (its settings file is
/// CameraUnlock.ini, and it names it in its log), in ASCII or UTF-16.
const MOD_MARK: &[u8] = b"CameraUnlock";

pub fn carries_mark(bytes: &[u8]) -> bool {
    carries(bytes, MOD_MARK)
}

/// `bytes` hold `text`, in ASCII or UTF-16.
pub(super) fn carries(bytes: &[u8], text: &[u8]) -> bool {
    let wide: Vec<u8> = text.iter().flat_map(|&b| [b, 0]).collect();
    bytes.windows(text.len()).any(|w| w == text) || bytes.windows(wide.len()).any(|w| w == wide.as_slice())
}

pub(super) fn is_binary(p: &Path) -> bool {
    p.extension().is_some_and(|x| x.eq_ignore_ascii_case("dll") || x.eq_ignore_ascii_case("asi"))
}

/// A file a loader runs in the game: a binary, or a script or jar a loader starts. The table
/// also lists the mod's logs, .pdb files and old copies as its plugin; those never run.
fn runs(p: &Path) -> bool {
    is_binary(p) || p.extension().is_some_and(|x| x.eq_ignore_ascii_case("lua") || x.eq_ignore_ascii_case("jar"))
}

/// The file's name as it is written.
fn file_name(p: &Path) -> String {
    p.file_name().expect("a file path has a name").to_string_lossy().into_owned()
}

fn name_of(p: &Path) -> String {
    p.file_name().expect("a file path has a name").to_string_lossy().to_ascii_lowercase()
}

/// A name only our mods use: their settings are CameraUnlock.ini or <Game>HeadTracking.ini,
/// their logs and builds <Game>HeadTracking.*.
fn our_name(p: &Path) -> bool {
    let n = name_of(p);
    n.contains("headtracking") || n.contains("cameraunlock")
}

/// A name no other author's mod is likely to share: CameraUnlock.*, or <Game>HeadTracking.*,
/// not a bare HeadTracking.*, which other head tracking mods use too.
pub(super) fn distinct_name(p: &Path) -> bool {
    let n = name_of(p);
    let stem = n.split('.').next().unwrap_or_default();
    stem.contains("cameraunlock") || (stem.contains("headtracking") && stem != "headtracking")
}

const BACKUP_SUFFIXES: &[&str] = &[".lopari-backup", ".backup", ".original"];

/// The folders a loader loads other mods from, relative to the game folder.
fn loader_mod_dirs(kind: &str) -> &'static [&'static str] {
    let k = kind.to_ascii_lowercase();
    if k.starts_with("bepinex") {
        &["BepInEx/plugins", "BepInEx/patchers"]
    } else if k.starts_with("melonloader") {
        &["Mods", "Plugins", "UserLibs"]
    } else if k.starts_with("reframework") {
        &["reframework/plugins", "reframework/autorun"]
    } else {
        &[]
    }
}

/// Every folder any loader loads other mods from, for a Lopari receipt's loader files, which
/// do not say which loader they are.
const ANY_LOADER_MOD_DIRS: &[&str] =
    &["BepInEx/plugins", "BepInEx/patchers", "Mods", "Plugins", "UserLibs", "reframework/plugins", "reframework/autorun"];

/// The folder a mod whose table `exe` is `rel` installs into, for the game running from
/// `exe`: `exe` with `rel`'s parts taken off its end, compared without case.
pub(super) fn root_for(exe: &Path, rel: &str) -> Option<PathBuf> {
    let mut p = exe.to_path_buf();
    for part in rel.split('/').rev() {
        if !p.file_name()?.to_string_lossy().eq_ignore_ascii_case(part) {
            return None;
        }
        p = p.parent()?.to_path_buf();
    }
    Some(p)
}

/// One step of taking a mod out. Paths are absolute.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "op", rename_all = "snake_case")]
pub enum Step {
    Remove { path: PathBuf, why: String },
    /// The game's original comes back from `backup` over the mod's file at `path`.
    Restore { path: PathBuf, backup: PathBuf, why: String },
    /// Lopari's receipt for this install, moved out so Lopari no longer lists the mod.
    MoveReceipt { path: PathBuf, why: String },
    /// A file other mods share has what the mod's installer added taken out of it: `content` is
    /// written over it, while it is still the file whose SHA-256 is `was`.
    Rewrite {
        path: PathBuf,
        was: String,
        #[serde(skip)]
        content: Vec<u8>,
        why: String,
    },
}

impl Step {
    pub fn path(&self) -> &Path {
        match self {
            Step::Remove { path, .. } | Step::Restore { path, .. } | Step::MoveReceipt { path, .. } | Step::Rewrite { path, .. } => path,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Left {
    pub path: PathBuf,
    pub why: String,
}

/// One of our old mods installed beside a game, and how it comes out.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Found {
    /// The mods' names, as their installers call them.
    pub names: Vec<String>,
    pub repos: Vec<String>,
    /// The folder they are installed in.
    pub root: PathBuf,
    /// Their files that load into the game, relative to `root`.
    pub loads: Vec<String>,
    pub steps: Vec<Step>,
    pub left: Vec<Left>,
    /// The game's folder, when `root` is somewhere else and something of the mod's is in both.
    pub game: Option<PathBuf>,
    /// Why Headstart will not take them out itself, when it will not. `uninstall` refuses then.
    pub unsupported: Vec<String>,
    /// What stops the removal as things stand, each a sentence saying what the player can do.
    /// `uninstall` refuses then.
    pub blocked: Vec<Msg>,
    /// What `root` is to the player: "the game's folder", or "OWML's Mods folder".
    pub place: Msg,
    /// Folders the removal empties go too, up to `root`. Not in a folder the game itself keeps
    /// its own folders in (BeamNG's user folder).
    pub tidy_folders: bool,
}

/// What says a file is ours.
enum Evidence {
    /// The mod's own build or file.
    Ours(String),
    /// A third-party loader our repos vendor: ours only where the mod installed it.
    Vendored(String),
    /// A copy of a Windows DLL the mod's proxy forwards to: the mod's to take out, but no sign
    /// on its own that the mod is installed.
    SystemCopy(String, PathBuf),
}

/// A file one of the mods names.
struct Named {
    path: PathBuf,
    role: Role,
    backup: bool,
    /// Where the installer moved the game's file of this name, when the table says.
    original: Option<PathBuf>,
    /// The SHA-256 a Lopari receipt recorded for it.
    receipt_hash: Option<String>,
    /// The matched mod (index) whose table entry names it, when one does.
    by: Option<usize>,
}

/// A Lopari receipt's loader files (path, SHA-256), with whether it says the mod installed them.
type ReceiptLoader = (bool, Vec<(PathBuf, String)>);

/// Looks for our old mods beside the game running from `exe`. `lopari_receipts` is Lopari's
/// receipts folder. `None` unless one of the mod's own plugins or proxies is there: settings,
/// logs and loaders a removed mod left behind are not reported.
pub fn find(exe: &Path, lopari_receipts: &Path) -> Result<Option<Found>, Error> {
    let roaming = dirs::config_dir().ok_or_else(|| Error::Invalid("Windows gave HeadStart no roaming app data folder".into()))?;
    let local = dirs::data_local_dir().ok_or_else(|| Error::Invalid("Windows gave HeadStart no local app data folder".into()))?;
    // cmd's `if defined` takes an empty variable as unset.
    let beamng = super::beamng::user_folder(&local, std::env::var_os("BEAMNG_USER_FOLDER").filter(|v| !v.is_empty()).map(PathBuf::from));
    find_in(table(), exe, lopari_receipts, &Places { roaming, beamng })
}

/// Where mods that are not beside the game go on this machine.
pub(super) struct Places {
    /// The roaming app data folder, where Outer Wilds Mod Manager keeps OWML.
    pub(super) roaming: PathBuf,
    /// BeamNG's user folder, as the BeamNG mod's installer finds it.
    pub(super) beamng: PathBuf,
}

pub(super) fn find_in(table: &Table, exe: &Path, lopari_receipts: &Path, places: &Places) -> Result<Option<Found>, Error> {
    let mut by_root: BTreeMap<String, (PathBuf, Vec<&Mod>)> = BTreeMap::new();
    for m in &table.mods {
        if let Some(root) = root_for(exe, &m.exe) {
            by_root.entry(key(&root)).or_insert_with(|| (root, Vec::new())).1.push(m);
        }
    }
    // The longest match of the executable's path is the most specific.
    let Some((root, mods)) = by_root.into_values().min_by_key(|(r, _)| r.components().count()) else { return Ok(None) };
    // The table holds an OWML mod to its executable alone.
    if let Some((m, o)) = mods.iter().find_map(|m| m.owml.as_ref().map(|o| (*m, o))) {
        return super::owml::find(table, m, o, &root, &places.roaming, lopari_receipts);
    }
    if let Some((m, b)) = mods.iter().find_map(|m| m.beamng.as_ref().map(|b| (*m, b))) {
        return super::beamng::find(m, b, &root, &places.beamng, lopari_receipts);
    }
    Planner::new(table, exe, &root, &mods, lopari_receipts)?.plan()
}

struct Planner<'a> {
    table: &'a Table,
    root: PathBuf,
    exe: PathBuf,
    /// Where the game finds a DLL its folder does not have, read from the executable only when
    /// a decision needs it: a Microsoft Store game's executable cannot be opened, and a game
    /// with nothing of the mod's in it never needs it.
    system_dir: std::cell::OnceCell<PathBuf>,
    mods: Vec<&'a Mod>,
    blocked: Vec<Msg>,
    receipts: Vec<Receipt>,
    states: Vec<State>,
    steps: Vec<Step>,
    left: Vec<Left>,
    /// The ASI loaders left in place because they load another author's mod.
    held_asi_loaders: Vec<PathBuf>,
    loads: Vec<String>,
    loading: BTreeSet<usize>,
    /// One of the mod's own files that load into the game is there: a plugin or a proxy shown
    /// to be ours. Only that makes the mod installed; its settings, its logs, a loader it
    /// installed or a game file waiting to be put back do not.
    matters: bool,
    /// A file stays that the state file or Lopari's receipt governs (a loader that also loads
    /// something else, an original that is gone), so those records stay too, for whoever
    /// takes the rest out.
    holds_record: bool,
    /// The mod's own binaries that stay.
    held_own: Vec<PathBuf>,
    /// Copies of Windows DLLs planned to come out, with the proxy each is for.
    system_copies: Vec<(PathBuf, PathBuf)>,
}

/// The backups found beside a file of the mod's.
struct Backups {
    /// The game's original: the first backup that is not itself a copy of the mod.
    original: Option<PathBuf>,
    /// Backups that are copies of the mod or its loader, which the game never had.
    stale: Vec<PathBuf>,
    /// Lopari recorded a backup here, and it is gone.
    gone: Option<PathBuf>,
}

impl<'a> Planner<'a> {
    fn new(table: &'a Table, exe: &Path, root: &Path, mods: &[&'a Mod], lopari_receipts: &Path) -> Result<Self, Error> {
        let exe_dir = exe.parent().expect("an executable is in a folder");
        let mut states: Vec<State> = Vec::new();
        for d in [root, exe_dir] {
            if let Some(s) = read_state(d)? {
                if !states.iter().any(|x| key(&x.path) == key(&s.path)) {
                    states.push(s);
                }
            }
        }
        let packages: Vec<String> = mods.iter().map(|m| m.repo.trim_end_matches("-headtracking").to_string()).collect();
        Ok(Planner {
            table,
            root: root.to_path_buf(),
            exe: exe.to_path_buf(),
            system_dir: std::cell::OnceCell::new(),
            mods: mods.to_vec(),
            blocked: Vec::new(),
            receipts: receipts(lopari_receipts, root, &packages)?,
            states,
            steps: Vec::new(),
            left: Vec::new(),
            held_asi_loaders: Vec::new(),
            loads: Vec::new(),
            loading: BTreeSet::new(),
            matters: false,
            holds_record: false,
            held_own: Vec::new(),
            system_copies: Vec::new(),
        })
    }

    /// The game finds a DLL of this name in the system folder once the mod's is out.
    fn windows_has(&self, name: &str) -> Result<bool, Error> {
        // A Wine prefix's file names are in lower case, which Linux tells apart.
        let name = if cfg!(windows) { name.to_string() } else { name.to_ascii_lowercase() };
        is_file(&self.system_dir()?.join(name))
    }

    fn system_dir(&self) -> Result<&Path, Error> {
        if self.system_dir.get().is_none() {
            let d = system_dir_for(&self.exe)?;
            self.system_dir.set(d).expect("set once, just checked empty");
        }
        Ok(self.system_dir.get().expect("set above"))
    }

    fn rel(&self, p: &Path) -> String {
        p.strip_prefix(&self.root).unwrap_or(p).to_string_lossy().replace('\\', "/")
    }

    fn leave(&mut self, path: &Path, why: String) {
        self.left.push(Left { path: path.to_path_buf(), why });
    }

    /// A file stays that the install records govern.
    fn hold(&mut self, path: &Path, why: String) {
        self.holds_record = true;
        self.leave(path, why);
    }

    /// A file of the mod's that loads stays. When it is the mod's own (`own`), not a loader at
    /// its name, the mod still loads into the game: Headstart still refuses to turn on beside it,
    /// and still offers what it can take out.
    fn hold_loading(&mut self, n: &Named, own: bool, why: String) {
        self.hold(&n.path, why);
        if is_binary(&n.path) {
            self.loads.push(self.rel(&n.path));
            self.held_own.push(n.path.clone());
            if own {
                self.matters = true;
                if let Some(i) = n.by {
                    self.loading.insert(i);
                }
            }
        }
    }

    /// A state file for this framework, or a Lopari receipt listing these files as its loader,
    /// says the mod installed the loader.
    fn loader_by_us(&self, kind: &str, files: &[PathBuf]) -> bool {
        let k = framework(kind);
        let by_state = !k.is_empty() && self.states.iter().any(|s| s.installed_by_us == Some(true) && s.kind.as_deref().is_some_and(|t| framework(t) == k));
        let by_receipt = self.receipts.iter().any(|r| {
            !r.legacy && r.loader_by_us && r.files.iter().any(|(p, _, source)| source == "loader" && files.iter().any(|f| key(f) == key(p)))
        });
        by_state || by_receipt
    }

    fn taken(&self, p: &Path) -> bool {
        self.steps.iter().any(|s| key(s.path()) == key(p) || matches!(s, Step::Restore { backup, .. } if key(backup) == key(p)))
    }

    /// A backup is a build of a mod's or a loader they vendor, or carries the mod's mark. A
    /// backup's name ends in .backup and the like, so the mark is looked for whatever it is.
    fn is_mod_copy(&self, p: &Path) -> Result<bool, Error> {
        let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
        let h = format!("{:x}", Sha256::digest(&bytes));
        Ok(self.table.builds.contains_key(&h) || self.table.vendored.contains_key(&h) || carries_mark(&bytes))
    }

    /// The file is the mod's own and runs in the game: evidence that it is ours, and not a
    /// loader our repos vendor (Lopari's receipts record a vendored ASI loader as part of the
    /// package, so its receipt hash alone does not make it the mod).
    fn own(&self, p: &Path, n: &Named, evidence: &Option<Evidence>) -> Result<bool, Error> {
        Ok(matches!(evidence, Some(Evidence::Ours(_)))
            && matches!(n.role, Role::Plugin | Role::Proxy)
            && runs(p)
            && !self.table.vendored.contains_key(&sha256_file(p)?))
    }

    fn evidence(&self, p: &Path, n: &Named) -> Result<Option<Evidence>, Error> {
        let h = sha256_file(p)?;
        if n.receipt_hash.as_deref() == Some(h.as_str()) {
            return Ok(Some(Evidence::Ours("its SHA-256 is the one Lopari's receipt recorded".into())));
        }
        if let Some(from) = self.table.builds.get(&h) {
            return Ok(Some(Evidence::Ours(format!("its SHA-256 matches {from}"))));
        }
        if let Some(from) = self.table.vendored.get(&h) {
            return Ok(Some(Evidence::Vendored(format!("its SHA-256 matches {from}"))));
        }
        let binary = is_binary(p);
        if binary && n.role != Role::Config && n.role != Role::Leftover {
            let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
            if carries_mark(&bytes) {
                return Ok(Some(Evidence::Ours("it carries the CameraUnlock mark".into())));
            }
        }
        if let Some(i) = n.by {
            let repo = &self.mods[i].repo;
            // A name only our mods use is enough for what the mod's uninstall names; a plain
            // HeadTracking.* only once the mod's own binary here has been shown to be ours.
            if n.role != Role::Proxy && (distinct_name(p) || (!binary && our_name(p) && self.loading.contains(&i))) {
                return Ok(Some(Evidence::Ours(format!("{repo} installs it under this name"))));
            }
            if binary && n.role == Role::Plugin {
                if let Some((why, proxy)) = self.system_copy(p, i, &h)? {
                    return Ok(Some(Evidence::SystemCopy(why, proxy)));
                }
            }
        }
        Ok(None)
    }

    /// `p` (SHA-256 `h`) is `<name>_orig.dll` or `<name>_real.dll` beside the proxy `<name>.dll`
    /// mod `i` puts in, and the same bytes as Windows' own `<name>.dll`: the copy a shim's
    /// installer takes so the proxy has the real DLL to forward to. Returns why, and the proxy.
    fn system_copy(&self, p: &Path, i: usize, h: &str) -> Result<Option<(String, PathBuf)>, Error> {
        let name = name_of(p);
        let Some(stem) = name.strip_suffix(".dll") else { return Ok(None) };
        let Some(base) = ["_orig", "_real"].iter().find_map(|s| stem.strip_suffix(s)).map(|b| format!("{b}.dll")) else { return Ok(None) };
        let dir = p.parent().expect("a file is in a folder");
        let proxied = self.mods[i].files.iter().any(|f| f.role == Role::Proxy && key(&join(&self.root, &f.path)) == key(&dir.join(&base)));
        if !proxied {
            return Ok(None);
        }
        let windows = self.system_dir()?.join(&base);
        if !is_file(&windows)? || sha256_file(&windows)? != h {
            return Ok(None);
        }
        Ok(Some((format!("the same bytes as Windows' own {}, copied for the mod's {base} to forward to", windows.display()), dir.join(&base))))
    }

    fn backups_of(&self, n: &Named) -> Result<Backups, Error> {
        let mut found = Backups { original: None, stale: Vec::new(), gone: None };
        let mut candidates = Vec::new();
        if let Some((_, b)) = self.receipts.iter().flat_map(|r| &r.backups).find(|(o, _)| key(o) == key(&n.path)) {
            candidates.push(b.clone());
        }
        candidates.extend(n.original.clone());
        candidates.extend(BACKUP_SUFFIXES.iter().map(|s| PathBuf::from(format!("{}{s}", n.path.display()))));
        let live = if is_file(&n.path)? { Some(sha256_file(&n.path)?) } else { None };
        let mut seen = BTreeSet::new();
        for (i, b) in candidates.into_iter().enumerate() {
            if !seen.insert(key(&b)) {
                continue;
            }
            if !is_file(&b)? {
                if i == 0 && found.gone.is_none() && self.receipts.iter().flat_map(|r| &r.backups).any(|(_, rb)| key(rb) == key(&b)) {
                    found.gone = Some(b);
                }
                continue;
            }
            let h = sha256_file(&b)?;
            if self.is_mod_copy(&b)? || live.as_deref() == Some(h.as_str()) || n.receipt_hash.as_deref() == Some(h.as_str()) {
                found.stale.push(b);
            } else if found.original.is_none() {
                found.original = Some(b);
            }
        }
        if found.original.is_some() {
            found.gone = None;
        }
        Ok(found)
    }

    /// Other .asi files an ASI loader at `proxy` would load.
    fn asi_others(&self, proxy: &Path) -> Result<Vec<String>, Error> {
        let dir = proxy.parent().expect("a file is in a folder");
        let mut out = Vec::new();
        for d in [dir.to_path_buf(), dir.join("scripts"), dir.join("plugins")] {
            if !matches!(kind_of(&d)?, Kind::Dir) {
                continue;
            }
            for e in std::fs::read_dir(&d).map_err(io(format!("listing {}", d.display())))? {
                let p = e.map_err(io(format!("listing {}", d.display())))?.path();
                if p.extension().is_some_and(|x| x.eq_ignore_ascii_case("asi")) && !self.taken(&p) {
                    out.push(self.rel(&p));
                }
            }
        }
        Ok(out)
    }

    fn file(&mut self, n: &Named) -> Result<(), Error> {
        let binary = is_binary(&n.path);
        if !is_file(&n.path)? {
            return self.restore_stranded_original(n, binary);
        }
        let evidence = self.evidence(&n.path, n)?;
        let own = self.own(&n.path, n, &evidence)?;
        let copy_for = match &evidence {
            Some(Evidence::SystemCopy(_, proxy)) => Some(proxy.clone()),
            _ => None,
        };
        if !binary && !n.backup {
            self.unbacked_file(n, evidence, own);
            return Ok(());
        }
        let Some(why) = self.why_ours(n, evidence) else { return Ok(()) };
        let backups = self.backups_of(n)?;
        let name = name_of(&n.path);
        match (&backups.original, &backups.gone) {
            (Some(b), _) => {
                let bname = b.file_name().expect("a backup has a name").to_string_lossy().to_string();
                self.steps.push(Step::Restore { path: n.path.clone(), backup: b.clone(), why: format!("ours ({why}); the game's original comes back from {bname}") });
            }
            (None, Some(gone)) => {
                self.hold_loading(n, own, format!("ours ({why}), but Lopari recorded the game's original as {}, which is gone", gone.display()));
                return Ok(());
            }
            (None, None) if (n.backup || !backups.stale.is_empty()) && !self.windows_has(&name)? => {
                self.hold_loading(n, own, format!("ours ({why}), but the game's own file of this name is not there to put back, and the game may need one"));
                return Ok(());
            }
            (None, None) => {
                let tail = if n.backup || !backups.stale.is_empty() {
                    format!("the game finds its own {name} in {} once this is gone", self.system_dir()?.display())
                } else {
                    "the mod's own file".to_string()
                };
                self.steps.push(Step::Remove { path: n.path.clone(), why: format!("ours ({why}); {tail}") });
            }
        }
        for b in &backups.stale {
            self.steps.push(Step::Remove { path: b.clone(), why: "a backup that is itself a copy of the mod or its loader, not the game's".into() });
        }
        if let Some(proxy) = copy_for {
            // Windows' DLL is not the mod loading; it goes only if the proxy does (settled once
            // every file is looked at).
            self.system_copies.push((n.path.clone(), proxy));
        } else if binary {
            self.loads.push(self.rel(&n.path));
            if own {
                self.matters = true;
                if let Some(i) = n.by {
                    self.loading.insert(i);
                }
            }
        }
        Ok(())
    }

    /// The mod's file is gone (an earlier removal that stopped, a verify) but the game's
    /// original is still aside: it goes back, when something of the mod's own is still
    /// there for Headstart to offer to take out.
    fn restore_stranded_original(&mut self, n: &Named, binary: bool) -> Result<(), Error> {
        let on_record = !self.states.is_empty() || self.receipts.iter().any(|r| !r.legacy);
        if (n.backup || binary) && on_record {
            if let Some(b) = self.backups_of(n)?.original {
                let name = b.file_name().expect("a backup has a name").to_string_lossy().to_string();
                self.steps.push(Step::Restore { path: n.path.clone(), backup: b, why: format!("the mod's file is gone and the game's original is still aside as {name}") });
            }
        }
        Ok(())
    }

    /// A file that is no binary and took no game file's place comes out when it is shown to be
    /// the mod's own.
    fn unbacked_file(&mut self, n: &Named, evidence: Option<Evidence>, own: bool) {
        match evidence {
            Some(Evidence::Ours(why) | Evidence::SystemCopy(why, _)) => {
                self.steps.push(Step::Remove { path: n.path.clone(), why });
                if own {
                    self.loads.push(self.rel(&n.path));
                    self.matters = true;
                }
            }
            _ => self.leave(&n.path, "the mod's uninstall names it, but nothing shows it is the mod's own: other mods or the game may use a file of this name".into()),
        }
    }

    /// Why a binary, or a file put in a game file's place, is ours to take out. `None` once it
    /// is left where it is, with the reason.
    fn why_ours(&mut self, n: &Named, evidence: Option<Evidence>) -> Option<String> {
        match evidence {
            Some(Evidence::Ours(why) | Evidence::SystemCopy(why, _)) => Some(why),
            Some(Evidence::Vendored(from)) if n.role == Role::Proxy => {
                if !self.loader_by_us("asiloader", std::slice::from_ref(&n.path)) {
                    self.leave(&n.path, format!("a loader ({from}) that no .headtracking-state.json or Lopari receipt says the mod installed: it may be the player's"));
                    return None;
                }
                Some(format!("the ASI loader the mod installed ({from})"))
            }
            Some(Evidence::Vendored(from)) => {
                self.leave(&n.path, format!("a third-party file ({from}) where the mod puts its own"));
                None
            }
            None => {
                self.leave(&n.path, "not recognisably ours: no known SHA-256 and no CameraUnlock mark, so it is the game's or another mod's".into());
                None
            }
        }
    }

    /// Files in a loader's mod folders `dirs` that are not coming out, except beside our own
    /// files in a folder of the mod's (its .pdb, say).
    fn foreign_in(&self, dirs: &[&str], loader_files: &[(PathBuf, String)]) -> Result<Vec<String>, Error> {
        let mut out = Vec::new();
        for d in dirs {
            let d = join(&self.root, d);
            if !matches!(kind_of(&d)?, Kind::Missing) {
                no_link_between(&self.root, &d)?;
            }
            let ours: Vec<PathBuf> =
                self.steps.iter().filter_map(|s| s.path().parent()).filter(|p| within(p, &d) && key(p) != key(&d)).map(Path::to_path_buf).collect();
            for f in walk(&d)? {
                let loaders_own = loader_files.iter().any(|(p, _)| key(p) == key(&f));
                if !self.taken(&f) && !loaders_own && !ours.iter().any(|o| within(&f, o)) {
                    out.push(self.rel(&f));
                }
            }
        }
        Ok(out)
    }

    /// The content a planned rewrite of `p` leaves, when one is planned.
    fn rewritten(&self, p: &Path) -> Option<&[u8]> {
        self.steps.iter().find_map(|s| match s {
            Step::Rewrite { path, content, .. } if key(path) == key(p) => Some(content.as_slice()),
            _ => None,
        })
    }

    fn loader(&mut self, kind: &str, by_us: bool, files: &[(PathBuf, String)], mod_dirs: &[&str]) -> Result<(), Error> {
        let mut present = Vec::new();
        for (p, h) in files {
            if is_file(p)? && (!self.taken(p) || self.rewritten(p).is_some()) {
                present.push((p.clone(), h.clone()));
            }
        }
        let Some(first) = present.iter().map(|(p, _)| p.clone()).find(|p| self.rewritten(p).is_none()) else { return Ok(()) };
        // A loader whose proxy stays (kept for another author's mod, or with no original to put
        // back) keeps the files that came with it.
        let stays = |p: &Path| self.held_asi_loaders.iter().chain(self.left.iter().map(|l| &l.path)).any(|h| key(h) == key(p));
        if let Some(held) = files.iter().map(|(p, _)| p).find(|p| is_binary(p) && stays(p)).cloned() {
            // Install records stay only for a file they govern: one kept for the mod's sake.
            let governed = self.held_asi_loaders.iter().chain(&self.held_own).any(|h| key(h) == key(&held));
            let stay: Vec<PathBuf> = present.into_iter().map(|(p, _)| p).filter(|p| self.rewritten(p).is_none() && !stays(p)).collect();
            for p in stay {
                let why = format!("part of the {kind} loader, which stays with {}", name_of(&held));
                if governed {
                    self.hold(&p, why);
                } else {
                    self.leave(&p, why);
                }
            }
            return Ok(());
        }
        if !by_us {
            self.leave(&first, format!("the {kind} loader stays: no .headtracking-state.json or Lopari receipt says the mod installed it"));
            return Ok(());
        }
        let others = self.foreign_in(mod_dirs, files)?;
        if !others.is_empty() {
            self.hold(&first, format!("the {kind} loader stays: it also loads {}", others.join(", ")));
            return Ok(());
        }
        // A loader binary that is not what was installed (another version) would be left
        // without the rest of its loader, so the loader stays whole.
        for (p, h) in &present {
            if is_binary(p) && self.rewritten(p).is_none() && sha256_file(p)? != *h {
                let p = p.clone();
                self.leave(&p, format!("the {kind} loader stays: this part of it is not the one the mod installed (another version), so none of it comes out"));
                return Ok(());
            }
        }
        for (p, h) in present {
            let now = match self.rewritten(&p) {
                Some(c) => format!("{:x}", Sha256::digest(c)),
                None => sha256_file(&p)?,
            };
            if now != h {
                self.leave(&p, format!("part of the {kind} loader, but changed since it was installed (settings the player or the loader wrote)"));
                continue;
            }
            let why = if self.rewritten(&p).is_some() {
                // What the mod added is all that changed it, so it goes whole with the loader.
                self.steps.retain(|s| !(matches!(s, Step::Rewrite { .. }) && key(s.path()) == key(&p)));
                format!("part of the {kind} loader the mod installed, unchanged since but for the mod's own line")
            } else {
                format!("part of the {kind} loader the mod installed, unchanged since")
            };
            self.steps.push(Step::Remove { path: p, why });
        }
        Ok(())
    }

    /// The site JVM config `j` comes out while it names one of the mod's jars, as the mod's
    /// uninstall does; one that names none of them is the player's or another mod's.
    fn jvm_site(&mut self, j: &JvmSite) -> Result<(), Error> {
        let path = join(&self.root, &j.path);
        if !is_file(&path)? {
            return Ok(());
        }
        let bytes = std::fs::read(&path).map_err(io(format!("reading {}", path.display())))?;
        match j.jars.iter().find(|jar| carries(&bytes, jar.as_bytes())) {
            Some(jar) => {
                self.loads.push(self.rel(&path));
                self.matters = true;
                self.steps.push(Step::Remove { path, why: format!("the site JVM config the mod's installer wrote: it starts the game with {jar}") });
            }
            None => self.leave(&path, "a site JVM config that names none of the mod's jars: the player's or another mod's".into()),
        }
        Ok(())
    }

    /// The bytes of `p` hold one of `markers`.
    fn marked(p: &Path, markers: &[String]) -> Result<Option<String>, Error> {
        let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
        Ok(markers.iter().find(|m| carries(&bytes, m.as_bytes())).cloned())
    }

    /// The game assembly a patcher rewrote. A patched one comes back from the first copy kept
    /// before the patch that is itself clean; with none, nothing is taken out and the player is
    /// told to have the store put the game's own back. A clean one is the game's current build
    /// (an update or a file check replaced the patched one) and stays: an older copy is never
    /// put over it. Every copy kept beside it comes out either way.
    fn patch(&mut self, p: &Patch) -> Result<(), Error> {
        let target = join(&self.root, &p.target);
        let asm = file_name(&target);
        let mut copies: Vec<PathBuf> = p.backups.iter().map(|b| join(&self.root, b)).collect();
        for (t, b) in self.receipts.iter().flat_map(|r| &r.patches) {
            if key(t) == key(&target) && !copies.iter().any(|c| key(c) == key(b)) {
                copies.push(b.clone());
            }
        }
        let mut present: Vec<(PathBuf, Option<String>)> = Vec::new();
        for c in copies {
            if is_file(&c)? {
                let mark = Self::marked(&c, &p.markers)?;
                present.push((c, mark));
            }
        }
        let live = match kind_of(&target)? {
            Kind::File => Some(Self::marked(&target, &p.markers)?),
            Kind::Missing => None,
            _ => return Err(Error::Invalid(format!("{} is not a plain file", target.display()))),
        };
        let clean = present.iter().find(|(_, m)| m.is_none()).map(|(c, _)| c.clone());
        let restored = match (&live, &clean) {
            (Some(Some(mark)), Some(b)) => {
                self.matters = true;
                self.loads.push(self.rel(&target));
                let bname = file_name(b);
                self.steps.push(Step::Restore { path: target.clone(), backup: b.clone(), why: format!("patched by the mod (it carries {mark}); the game's own comes back from {bname}, which carries no patch") });
                Some(b.clone())
            }
            (Some(Some(mark)), None) => {
                self.matters = true;
                self.loads.push(self.rel(&target));
                let copies = if present.is_empty() { "there is no copy of it from before the patch" } else { "every copy of it kept beside it is patched too" };
                self.blocked.push(msg!("oldmod.rust.patched", file = target.display().to_string()).because(format!("{mark}: {copies}")));
                return Ok(());
            }
            (None, Some(b)) => {
                let bname = file_name(b);
                self.steps.push(Step::Restore { path: target.clone(), backup: b.clone(), why: format!("the game's {asm} is gone, and the copy kept before the mod patched it, {bname}, carries no patch") });
                Some(b.clone())
            }
            (Some(None), _) | (None, None) => None,
        };
        for (c, mark) in present {
            if restored.as_ref().is_some_and(|r| key(r) == key(&c)) {
                continue;
            }
            let why = match (&mark, &live, &restored) {
                (Some(m), _, _) => format!("a copy of {asm} that carries the mod's patch ({m}), which is never put back"),
                (None, Some(None), _) => format!("an older copy of {asm} the mod's installer kept; {asm} itself carries no patch of the mod's (a game update or a file check replaced it), so this is not put back over it"),
                (None, _, Some(r)) => format!("another copy of {asm} kept before the patch; the game's own came back from {}", file_name(r)),
                (None, _, None) => format!("a copy of {asm} the mod's installer kept"),
            };
            self.steps.push(Step::Remove { path: c, why });
        }
        Ok(())
    }

    fn edit(&mut self, e: &Edit) -> Result<(), Error> {
        match e {
            Edit::ModsTxt { path, name } => self.mods_txt(&join(&self.root, path), name),
            Edit::JsonKey { path, key, stale } => self.json_key(&join(&self.root, path), key, stale),
        }
    }

    /// The mod's section comes out of a JSON object other mods share, and the snapshots its
    /// installer took of the file go with it, as the mod's uninstall does
    /// (cyberpunk-2077-headtracking scripts/uninstall.ps1 Remove-CetBindings). A file that is not
    /// a JSON object is left alone, as that uninstall leaves it.
    fn json_key(&mut self, path: &Path, k: &str, stale: &[String]) -> Result<(), Error> {
        if !is_file(path)? {
            return Ok(());
        }
        let bytes = std::fs::read(path).map_err(io(format!("reading {}", path.display())))?;
        let parsed = std::str::from_utf8(&bytes).ok().and_then(|t| serde_json::from_str::<serde_json::Value>(t.trim_start_matches('\u{feff}')).ok());
        let Some(serde_json::Value::Object(mut map)) = parsed else {
            self.leave(path, format!("not a JSON object HeadStart can read, so the mod's \"{k}\" section in it, if there is one, stays"));
            return Ok(());
        };
        if map.remove(k).is_none() {
            return Ok(());
        }
        let content = serde_json::to_string_pretty(&serde_json::Value::Object(map)).expect("a JSON value serialises");
        self.steps.push(Step::Rewrite {
            path: path.to_path_buf(),
            was: format!("{:x}", Sha256::digest(&bytes)),
            content: content.into_bytes(),
            why: format!("a file other mods share: the mod's \"{k}\" section comes out, and every other section stays"),
        });
        for s in stale {
            let p = join(&self.root, s);
            if is_file(&p)? {
                self.steps.push(Step::Remove { path: p, why: format!("the copy the mod's installer took of {} before adding its section, which its uninstall removes with the section", file_name(path)) });
            }
        }
        Ok(())
    }

    /// The `<name> : 1` line the mod's installer added to UE4SS's mods.txt comes out, and every
    /// other line stays as it is (uninstall-body.cmd :remove_ue4ss_mod, which drops each line
    /// that starts `<name> :`).
    fn mods_txt(&mut self, path: &Path, name: &str) -> Result<(), Error> {
        if !is_file(path)? {
            return Ok(());
        }
        let bytes = std::fs::read(path).map_err(io(format!("reading {}", path.display())))?;
        let prefix = format!("{name} :");
        let mut kept = Vec::with_capacity(bytes.len());
        let mut dropped = false;
        for line in bytes.split_inclusive(|&b| b == b'\n') {
            if line.starts_with(prefix.as_bytes()) {
                dropped = true;
            } else {
                kept.extend_from_slice(line);
            }
        }
        if dropped {
            self.steps.push(Step::Rewrite {
                path: path.to_path_buf(),
                was: format!("{:x}", Sha256::digest(&bytes)),
                content: kept,
                why: format!("UE4SS's list of mods to load: the \"{prefix} 1\" line the mod's installer added comes out, and every other line stays"),
            });
        }
        Ok(())
    }

    /// Another game the same mod serves from this folder (Mass Effect's three) still has the
    /// mod's own files in it, so the install record they share stays.
    fn still_installed_elsewhere(&self) -> Option<String> {
        let repos: BTreeSet<&str> = self.mods.iter().map(|m| m.repo.as_str()).collect();
        self.table
            .mods
            .iter()
            .filter(|m| repos.contains(m.repo.as_str()) && !self.mods.iter().any(|o| std::ptr::eq(*o, *m)))
            .filter(|m| m.files.iter().any(|f| f.role == Role::Plugin && distinct_name(Path::new(&f.path)) && join(&self.root, &f.path).is_file() && !self.taken(&join(&self.root, &f.path))))
            .map(|m| m.exe.clone())
            .next()
    }

    fn plan(mut self) -> Result<Option<Found>, Error> {
        // The site config first: one left naming a jar that is gone stops the game starting
        // (uninstall-body.cmd, the JavaAgent branch).
        let sites: Vec<&JvmSite> = self.mods.iter().filter_map(|m| m.jvm_site.as_ref()).collect();
        for j in &sites {
            self.jvm_site(j)?;
        }
        // The game's assembly before the files it loads: a patched assembly without them stops
        // the game (uninstall-body.cmd, the MonoCecil branch).
        let patches: Vec<&Patch> = self.mods.iter().flat_map(|m| &m.patches).collect();
        for p in &patches {
            self.patch(p)?;
        }
        let (named, receipt_loaders) = self.named();
        let mut named = self.unchanged_since_receipt(named)?;
        // The site config and the patched assembly and its copies are settled above.
        named.retain(|n| !sites.iter().any(|j| key(&join(&self.root, &j.path)) == key(&n.path)) && !self.taken(&n.path));
        // Binaries first: a plain HeadTracking.ini counts as the mod's once its DLL here has.
        named.sort_by_key(|n| !is_binary(&n.path));
        for n in &named {
            self.file(n)?;
        }
        // Only the mod's own files make it matter. The loader checks below walk folders that
        // may hold other mods' links, which they refuse, and must not block a game with no mod.
        if !self.matters {
            return Ok(None);
        }
        self.hold_asi_loaders_that_load_others(&named)?;
        let edits: Vec<&Edit> = self.mods.iter().flat_map(|m| &m.edits).collect();
        for e in edits {
            self.edit(e)?;
        }
        self.table_loaders()?;
        for (by_us, files) in receipt_loaders {
            self.loader("loader Lopari installed", by_us, &files, ANY_LOADER_MOD_DIRS)?;
        }
        self.hold_forward_targets();
        self.keep_copies_whose_proxy_stays();
        Ok(Some(self.found()))
    }

    /// Every file the mods' table entries and Lopari's receipts name, and each receipt's loader
    /// files with whether it says the mod installed them.
    fn named(&self) -> (Vec<Named>, Vec<ReceiptLoader>) {
        let mut named: Vec<Named> = Vec::new();
        for (i, m) in self.mods.iter().enumerate() {
            for f in &m.files {
                let path = join(&self.root, &f.path);
                if !named.iter().any(|n| key(&n.path) == key(&path)) {
                    let original = f.original.as_deref().map(|o| join(&self.root, o));
                    named.push(Named { path, role: f.role, backup: f.backup, original, receipt_hash: None, by: Some(i) });
                }
            }
        }
        let mut receipt_loaders = Vec::new();
        for r in self.receipts.iter().filter(|r| !r.legacy) {
            let mut loader = Vec::new();
            for (p, h, source) in &r.files {
                if source == "loader" {
                    loader.push((p.clone(), h.clone()));
                    continue;
                }
                match named.iter_mut().find(|n| key(&n.path) == key(p)) {
                    Some(n) => n.receipt_hash = Some(h.clone()),
                    None => {
                        let role = if is_binary(p) { Role::Plugin } else { Role::Config };
                        named.push(Named { path: p.clone(), role, backup: false, original: None, receipt_hash: Some(h.clone()), by: None });
                    }
                }
            }
            if !loader.is_empty() {
                receipt_loaders.push((r.loader_by_us, loader));
            }
            for (o, _) in &r.backups {
                if let Some(n) = named.iter_mut().find(|n| key(&n.path) == key(o)) {
                    n.backup = true;
                }
            }
        }
        (named, receipt_loaders)
    }

    /// A file only a receipt names is ours only while it is what the receipt recorded.
    fn unchanged_since_receipt(&mut self, named: Vec<Named>) -> Result<Vec<Named>, Error> {
        let mut kept = Vec::new();
        for n in named {
            if n.by.is_none() && is_file(&n.path)? && n.receipt_hash.as_deref() != Some(sha256_file(&n.path)?.as_str()) {
                self.leave(&n.path, "Lopari's receipt names it, but it has changed since Lopari installed it".into());
            } else {
                kept.push(n);
            }
        }
        Ok(kept)
    }

    /// The file is a build of one of the mods, by its SHA-256 or the mark it carries.
    fn is_mod_build(&self, p: &Path) -> Result<bool, Error> {
        let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
        Ok(self.table.builds.contains_key(&format!("{:x}", Sha256::digest(&bytes))) || carries_mark(&bytes))
    }

    /// An ASI loader stays while it also loads another mod. A proxy that is the mod's own
    /// build (a shim under a game DLL's name) loads no .asi, so it comes out whatever is beside it.
    fn hold_asi_loaders_that_load_others(&mut self, named: &[Named]) -> Result<(), Error> {
        let proxies: Vec<PathBuf> = self
            .steps
            .iter()
            .filter_map(|s| match s {
                Step::Remove { path, .. } | Step::Restore { path, .. } if named.iter().any(|n| key(&n.path) == key(path) && n.role == Role::Proxy) => Some(path.clone()),
                _ => None,
            })
            .collect();
        for p in proxies {
            if !is_file(&p)? || self.is_mod_build(&p)? {
                continue;
            }
            let others = self.asi_others(&p)?;
            if !others.is_empty() {
                let stale: Vec<PathBuf> = BACKUP_SUFFIXES.iter().map(|s| PathBuf::from(format!("{}{s}", p.display()))).collect();
                self.steps.retain(|s| key(s.path()) != key(&p) && !stale.iter().any(|b| key(b) == key(s.path())));
                let rel = self.rel(&p);
                self.loads.retain(|l| *l != rel);
                self.hold(&p, format!("the ASI loader stays: it also loads {}", others.join(", ")));
                self.held_asi_loaders.push(p);
            }
        }
        Ok(())
    }

    fn table_loaders(&mut self) -> Result<(), Error> {
        for i in 0..self.mods.len() {
            for l in &self.mods[i].loaders {
                let kind = l.kind.clone().or_else(|| self.mods[i].strategy.clone()).unwrap_or_else(|| "loader".into());
                let files: Vec<(PathBuf, String)> = l.files.iter().map(|f| (join(&self.root, &f.path), f.sha256.clone())).collect();
                let by_us = self.loader_by_us(&kind, &files.iter().map(|(p, _)| p.clone()).collect::<Vec<_>>());
                let dirs: Vec<&str> = if l.mod_dirs.is_empty() { loader_mod_dirs(&kind).to_vec() } else { l.mod_dirs.iter().map(String::as_str).collect() };
                self.loader(&kind, by_us, &files, &dirs)?;
            }
        }
        Ok(())
    }

    /// A copy of a Windows DLL stays while the DLL at its proxy's name stays: whatever that is,
    /// it may forward to the copy.
    fn keep_copies_whose_proxy_stays(&mut self) {
        for (copy, proxy) in std::mem::take(&mut self.system_copies) {
            let goes = !proxy.is_file() || self.steps.iter().any(|s| matches!(s, Step::Remove { path, .. } | Step::Restore { path, .. } if key(path) == key(&proxy)));
            if !goes && self.steps.iter().any(|s| key(s.path()) == key(&copy)) {
                self.steps.retain(|s| key(s.path()) != key(&copy));
                self.leave(&copy, format!("a copy of Windows' {}, which the {} that stays may forward to", name_of(&proxy), name_of(&proxy)));
            }
        }
    }

    /// A shim that stays forwards to its real DLL (opengl32.dll to opengl32_real.dll): that
    /// stays with it.
    fn hold_forward_targets(&mut self) {
        for held in std::mem::take(&mut self.held_own) {
            let stem = name_of(&held).split('.').next().unwrap_or_default().to_string();
            let dir = held.parent().expect("a file is in a folder").to_path_buf();
            let targets: Vec<PathBuf> = self
                .steps
                .iter()
                .map(|s| s.path().to_path_buf())
                .filter(|p| p.parent().is_some_and(|d| key(d) == key(&dir)) && is_binary(p) && key(p) != key(&held))
                .filter(|p| {
                    let n = name_of(p);
                    n.starts_with(&format!("{stem}_")) || n.starts_with(&format!("{stem}."))
                })
                .collect();
            for t in targets {
                self.steps.retain(|s| key(s.path()) != key(&t));
                self.loads.retain(|l| key(&join(&self.root, l)) != key(&t));
                self.hold(&t, format!("{} forwards to it, and stays", name_of(&held)));
            }
        }
    }

    /// What was found, once the install records are settled: they stay while a file they
    /// govern stays, and go last otherwise.
    fn found(mut self) -> Found {
        let states = std::mem::take(&mut self.states);
        let receipts = std::mem::take(&mut self.receipts);
        if let Some(other) = self.still_installed_elsewhere() {
            for s in &states {
                self.leave(&s.path, format!("the mod's install record stays: the mod is still installed for {other}"));
            }
            for r in &receipts {
                self.leave(&r.path, format!("Lopari's record of the install stays: the mod is still installed for {other}"));
            }
        } else if self.holds_record {
            for s in &states {
                self.leave(&s.path, "the mod's install record stays while files it governs stay".into());
            }
            for r in &receipts {
                self.leave(&r.path, "Lopari's record of the install stays while files it governs stay, so Lopari can take the rest out".into());
            }
        } else {
            for s in &states {
                self.steps.push(Step::Remove { path: s.path.clone(), why: "the mod's install record, which its uninstall removes last".into() });
            }
            for r in &receipts {
                let why = if r.legacy { "Lopari's record of an install older than its receipts, so Lopari stops listing the mod" } else { "Lopari's record of the install, which Lopari's own uninstall deletes" };
                self.steps.push(Step::MoveReceipt { path: r.path.clone(), why: why.into() });
            }
        }
        let mut unsupported: Vec<String> = self.mods.iter().flat_map(|m| m.unsupported.iter().map(move |u| format!("{} is {u}", m.name))).collect();
        let patched: Vec<PathBuf> = self.mods.iter().flat_map(|m| &m.patches).map(|p| join(&self.root, &p.target)).collect();
        if receipts.iter().flat_map(|r| &r.patches).any(|(t, _)| !patched.iter().any(|p| key(p) == key(t))) {
            unsupported.push("Lopari's receipt records a patched game file the mod's table entry does not name".into());
        }
        if receipts.iter().any(|r| r.jvm_site) && self.mods.iter().all(|m| m.jvm_site.is_none()) {
            unsupported.push("Lopari's receipt records a site JVM config the mod's table entry does not name".into());
        }
        let chosen: Vec<&Mod> = if self.loading.is_empty() { self.mods.clone() } else { self.loading.iter().map(|&i| self.mods[i]).collect() };
        let mut names: Vec<String> = chosen.iter().map(|m| m.name.clone()).collect();
        names.dedup();
        Found {
            names,
            repos: chosen.iter().map(|m| m.repo.clone()).collect(),
            root: self.root,
            loads: self.loads,
            steps: self.steps,
            left: self.left,
            unsupported,
            blocked: self.blocked,
            place: msg!("oldmod.rust.place.game"),
            game: None,
            tidy_folders: true,
        }
    }
}
