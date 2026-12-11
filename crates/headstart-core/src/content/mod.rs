// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Content: the profiles and engines of a content release (docs/updates.md), which take the
//! place of the ones Headstart's installer put in its `backend` folder. A set of them is
//! `%LocalAppData%\com.cameraunlock.desktop\content\<app>-r<revision>\`, holding a `backend`
//! folder laid out as the installer's and the marker `content.json`. It is built as
//! `.part-<app>-r<revision>` and renamed in whole, so a set that exists is complete.

use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs::File;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::game_files::DATA_DIR_FILE;
use crate::manifest::Backends;
use crate::package::store::{fetch_checked, io, remove_if_there, write_new, Progress, Source};
use crate::package::{Content, Download};
use crate::prefs::profile::game_defaults;
use crate::Error;

pub mod pack;

use pack::{is_toml, unpack, Holds};

const MARKER: &str = "content.json";

/// What a set was made from, and for.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Marker {
    pub app: String,
    pub revision: u64,
    /// The SHA-256 of its packs.
    pub profiles: String,
    pub engines: Option<String>,
    /// The `backend` folder of the Headstart it was made for, in full. A development build, or
    /// another copy of the same version, leaves it alone.
    pub installed: PathBuf,
}

/// A set that this copy of Headstart uses.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Set {
    pub dir: PathBuf,
    pub marker: Marker,
}

impl Set {
    pub fn backend(&self) -> PathBuf {
        self.dir.join("backend")
    }
}

fn full(path: &Path) -> Result<PathBuf, Error> {
    path.canonicalize().map_err(io(format!("resolving {}", path.display())))
}

fn set_dir(root: &Path, app: &str, revision: u64) -> PathBuf {
    root.join(format!("{app}-r{revision}"))
}

/// The set in `root` this copy of Headstart uses, its version `app` and its own backend folder
/// `installed`: the highest revision made for both.
pub fn active(root: &Path, app: &str, installed: &Path) -> Result<Option<Set>, Error> {
    let read = match std::fs::read_dir(root) {
        Ok(read) => read,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io(format!("listing {}", root.display()))(e)),
    };
    // A copy whose own backend folder is gone has nothing a set could be for.
    if !installed.is_dir() {
        return Ok(None);
    }
    let installed = full(installed)?;
    let mut best: Option<Set> = None;
    for e in read {
        let dir = e.map_err(io(format!("listing {}", root.display())))?.path();
        let revision = dir.file_name().and_then(|n| n.to_str()).and_then(|n| n.strip_prefix(app)?.strip_prefix("-r")?.parse::<u64>().ok());
        let Some(revision) = revision else { continue };
        let file = dir.join(MARKER);
        let text = std::fs::read_to_string(&file).map_err(io(format!("reading {}", file.display())))?;
        let marker: Marker = serde_json::from_str(&text).map_err(|e| Error::Invalid(format!("{} does not parse: {e}", file.display())))?;
        if marker.app == app && marker.revision == revision && marker.installed == installed && best.as_ref().is_none_or(|b| b.marker.revision < revision) {
            best = Some(Set { dir, marker });
        }
    }
    Ok(best)
}

/// Reads the backends in `dir` as Headstart does, with every profile's settings, which
/// Headstart itself reads only as it shows them.
pub fn load(dir: &Path) -> Result<Backends, Error> {
    let backends = Backends::load(dir)?;
    for b in &backends.list {
        for p in &b.profiles {
            let text = std::fs::read_to_string(&p.path).map_err(io(format!("reading {}", p.path.display())))?;
            game_defaults(&b.name, &p.path.display().to_string(), &text)?;
        }
    }
    Ok(backends)
}

/// Why a content release is not in use.
#[derive(Debug)]
pub enum Failed {
    /// It could not be fetched or put on disk, and may be another time.
    Later(Error),
    /// It is not a set this Headstart can use.
    Bad(Error),
}

impl Failed {
    /// Of work on a pack whose hash is right: what the pack says is wrong stays wrong.
    fn of(e: Error) -> Failed {
        match e {
            Error::Invalid(_) => Failed::Bad(e),
            e => Failed::Later(e),
        }
    }
}

/// The set of `content` made in `root`, for the copy of Headstart whose own backend folder is
/// `installed`, and what it loads as. `active` is the set in use, whose engines are copied where
/// they are the same ones. What `hold` gives is kept while `installed` is read.
pub fn install<G>(source: &dyn Source, root: &Path, content: &Content, installed: &Path, active: Option<&Set>, hold: impl FnOnce() -> G, progress: &mut dyn FnMut(Progress)) -> Result<(Set, Backends), Failed> {
    let installed = full(installed).map_err(Failed::Later)?;
    let dir = set_dir(root, &content.app, content.revision);
    let part = root.join(format!(".part-{}-r{}", content.app, content.revision));
    let made = fetch(source, &part, content, &installed, active, hold, progress).and_then(|()| {
        let marker = Marker {
            app: content.app.clone(),
            revision: content.revision,
            profiles: content.profiles.sha256.clone(),
            engines: content.engines.as_ref().map(|e| e.sha256.clone()),
            installed: installed.clone(),
        };
        load(&part.join("backend")).map_err(Failed::of)?;
        let text = serde_json::to_string(&marker).map_err(|e| Failed::Bad(Error::Invalid(format!("the content's marker: {e}"))))?;
        write_new(&part.join(MARKER), text.as_bytes()).map_err(Failed::Later)?;
        // One that is there was made for another copy, or would not load: out of the way in
        // one step, so one a game still has files of open stays as it is.
        let old = root.join(format!(".old-{}-r{}", content.app, content.revision));
        remove_if_there(&old).map_err(Failed::Later)?;
        if dir.is_dir() {
            std::fs::rename(&dir, &old).map_err(io(format!("renaming {}", dir.display()))).map_err(Failed::Later)?;
        }
        std::fs::rename(&part, &dir).map_err(io(format!("renaming {} to {}", part.display(), dir.display()))).map_err(Failed::Later)?;
        remove_if_there(&old).map_err(Failed::Later)?;
        let set = Set { dir: dir.clone(), marker };
        let backends = Backends::load(&set.backend()).map_err(Failed::Bad)?;
        Ok((set, backends))
    });
    if made.is_err() {
        // What stopped it is the error to report; what is left is cleared before the next try.
        let _ = remove_if_there(&part);
    }
    made
}

fn fetch<G>(source: &dyn Source, part: &Path, content: &Content, installed: &Path, active: Option<&Set>, hold: impl FnOnce() -> G, progress: &mut dyn FnMut(Progress)) -> Result<(), Failed> {
    remove_if_there(part).map_err(Failed::Later)?;
    std::fs::create_dir_all(part).map_err(io(format!("making {}", part.display()))).map_err(Failed::Later)?;
    let same = active.filter(|a| content.engines.as_ref().is_some_and(|e| a.marker.engines.as_deref() == Some(&e.sha256)));
    let total = content.profiles.size + content.engines.as_ref().filter(|_| same.is_none()).map_or(0, |e| e.size);
    let mut done = 0;
    let mut get = |pack: &Download, name: &str, total: u64| {
        let file = part.join(name);
        fetch_checked(source, &pack.url, &part.join(format!("{name}.part")), &file, &pack.sha256, pack.size, &mut |n| {
            done += n;
            progress(Progress { done, total });
        })
        .map(|()| file)
        .map_err(Failed::Later)
    };
    let profiles = get(&content.profiles, "profiles.pack", total)?;
    let to = part.join("backend");
    let backends = add_profiles(&to, &profiles).map_err(Failed::of)?;
    // The set in use has the engines of its own backends only, and a backend can come back.
    let same = same.filter(|a| backends.iter().all(|b| a.backend().join(b).is_dir()));
    let engines = content.engines.as_ref().filter(|_| same.is_none());
    let engines = engines.map(|e| get(e, "engines.pack", content.profiles.size + e.size)).transpose()?;
    let from = match (&engines, same) {
        (Some(pack), _) => Engines::Pack(pack),
        (None, Some(set)) => Engines::Folder(set.backend()),
        (None, None) => Engines::Folder(installed.to_path_buf()),
    };
    {
        let _held = hold();
        add_engines(&to, &backends, from, installed).map_err(Failed::of)?;
    }
    for pack in [Some(profiles), engines].into_iter().flatten() {
        remove_if_there(&pack).map_err(Failed::Later)?;
    }
    Ok(())
}

/// Where a set's engines come from.
pub enum Engines<'a> {
    Pack(&'a Path),
    /// A backend folder that has them already.
    Folder(PathBuf),
}

/// Puts together the backend folder `to`, which must not be there yet: the profiles pack's
/// manifests and profiles, and the engines of the backends it has.
pub fn assemble(to: &Path, profiles: &Path, engines: Engines, installed: &Path) -> Result<(), Error> {
    let backends = add_profiles(to, profiles)?;
    add_engines(to, &backends, engines, installed)
}

/// The names of the folders in `dir`.
fn folders(dir: &Path) -> Result<BTreeSet<OsString>, Error> {
    let what = || io(format!("listing {}", dir.display()));
    let mut out = BTreeSet::new();
    for e in std::fs::read_dir(dir).map_err(what())? {
        let e = e.map_err(what())?;
        if e.file_type().map_err(what())?.is_dir() {
            out.insert(e.file_name());
        }
    }
    Ok(out)
}

/// Unpacks the profiles pack into `to`. The names of the backends it has.
fn add_profiles(to: &Path, pack: &Path) -> Result<BTreeSet<OsString>, Error> {
    unpack(pack, to, Holds::Profiles)?;
    folders(to)
}

fn add_engines(to: &Path, backends: &BTreeSet<OsString>, engines: Engines, installed: &Path) -> Result<(), Error> {
    match engines {
        Engines::Folder(from) => {
            for name in backends {
                copy_engine(&from.join(name), &to.join(name))?;
            }
        }
        Engines::Pack(pack) => {
            unpack(pack, to, Holds::Engines)?;
            // The pack can be an earlier revision's, with a backend whose last game has gone since.
            for name in folders(to)?.difference(backends) {
                remove_if_there(&to.join(name))?;
            }
            for name in backends {
                copy_kept(&installed.join(name), &to.join(name))?;
            }
        }
    }
    Ok(())
}

/// Copies a backend's files but its manifests and profiles.
fn copy_engine(from: &Path, to: &Path) -> Result<(), Error> {
    if !from.is_dir() {
        // Loading the set names the DLL that is missing.
        return Ok(());
    }
    for e in std::fs::read_dir(from).map_err(io(format!("listing {}", from.display())))? {
        let path = e.map_err(io(format!("listing {}", from.display())))?.path();
        let dest = to.join(path.file_name().expect("a listed file has a name"));
        if path.is_dir() {
            copy_engine(&path, &dest)?;
        } else if !is_toml(&path) {
            copy(&path, &dest)?;
        }
    }
    Ok(())
}

/// Copies what stands beside a backend's DLL that no release put there: a game's settings from
/// before they were kept in one place, and the file that names another folder for them.
fn copy_kept(from: &Path, to: &Path) -> Result<(), Error> {
    if !from.is_dir() {
        return Ok(());
    }
    for e in std::fs::read_dir(from).map_err(io(format!("listing {}", from.display())))? {
        let path = e.map_err(io(format!("listing {}", from.display())))?.path();
        let name = path.file_name().expect("a listed file has a name").to_string_lossy().into_owned();
        if name == DATA_DIR_FILE || (name.starts_with("UniversalHeadTracking.") && name.ends_with(".ini")) {
            copy(&path, &to.join(&name))?;
        }
    }
    Ok(())
}

fn copy(from: &Path, to: &Path) -> Result<(), Error> {
    let what = || io(format!("copying {} to {}", from.display(), to.display()));
    let dir = to.parent().expect("a copied file is inside the set");
    std::fs::create_dir_all(dir).map_err(io(format!("making {}", dir.display())))?;
    let mut reader = File::open(from).map_err(what())?;
    let mut writer = File::create_new(to).map_err(what())?;
    std::io::copy(&mut reader, &mut writer).map_err(what())?;
    writer.sync_all().map_err(what())
}

/// Deletes everything in `root` but the folder `keep`, and the folders whose name starts with
/// `webcam-`. Only while no game has a backend loaded: it may be from a set that goes.
pub fn tidy(root: &Path, keep: Option<&Path>) -> Result<(), Error> {
    tidy_but(root, &|dir, name| keep == Some(dir) || name.starts_with(WEBCAM))
}

/// Renamed first, so one that cannot be deleted whole is not left as a set missing files.
fn remove_whole(root: &Path, dir: &Path, name: &str) -> Result<(), Error> {
    if name.starts_with('.') {
        return remove_if_there(dir);
    }
    let old = root.join(format!(".old-{name}"));
    remove_if_there(&old)?;
    std::fs::rename(dir, &old).map_err(io(format!("renaming {}", dir.display())))?;
    remove_if_there(&old)
}

const WEBCAM: &str = "webcam-";

/// Where the webcam tracker of `pack` is kept, there only once it is complete.
pub fn webcam_dir(root: &Path, pack: &Download) -> PathBuf {
    root.join(format!("{WEBCAM}{}", pack.sha256))
}

/// Downloads the webcam tracker of `pack` into its folder in `root`. `progress` is told the
/// length of each piece as it comes.
pub fn install_webcam(source: &dyn Source, root: &Path, pack: &Download, progress: &mut dyn FnMut(u64)) -> Result<(), Error> {
    let dir = webcam_dir(root, pack);
    let part = dir.with_extension("part");
    remove_if_there(&part)?;
    std::fs::create_dir_all(&part).map_err(io(format!("making {}", part.display())))?;
    let file = part.join("webcam.pack");
    fetch_checked(source, &pack.url, &part.join("webcam.pack.part"), &file, &pack.sha256, pack.size, progress)?;
    unpack(&file, &part.join("files"), Holds::Webcam)?;
    remove_if_there(&dir)?;
    std::fs::rename(part.join("files"), &dir).map_err(io(format!("renaming {} to {}", part.display(), dir.display())))?;
    remove_if_there(&part)
}

/// Deletes every webcam tracker in `root` but the one of `pack`.
pub fn tidy_webcams(root: &Path, pack: &Download) -> Result<(), Error> {
    let keep = webcam_dir(root, pack);
    tidy_but(root, &|dir, name| dir == keep || !name.trim_start_matches(".old-").starts_with(WEBCAM))
}

fn tidy_but(root: &Path, kept: &dyn Fn(&Path, &str) -> bool) -> Result<(), Error> {
    let read = match std::fs::read_dir(root) {
        Ok(read) => read,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
        Err(e) => return Err(io(format!("listing {}", root.display()))(e)),
    };
    let mut failed = Vec::new();
    for e in read {
        let dir = e.map_err(io(format!("listing {}", root.display())))?.path();
        let name = dir.file_name().unwrap_or_default().to_string_lossy().into_owned();
        if kept(&dir, &name) {
            continue;
        }
        if let Err(e) = remove_whole(root, &dir, &name) {
            failed.push(e.to_string());
        }
    }
    if failed.is_empty() { Ok(()) } else { Err(Error::Invalid(failed.join("; "))) }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MANIFEST: &str = "name = \"NAME\"\nlabel = \"L\"\ndll = \"UniversalHeadTracking.NAME.dll\"\n[[game]]\nlabel = \"G\"\nexe = [\"NAME.exe\"]\n";
    const PROFILE: &str = "[game]\nname = \"A game\"\nexe = \"a.exe\"\nanticheat = []\n";

    fn manifest(name: &str) -> Vec<u8> {
        MANIFEST.replace("NAME", name).into_bytes()
    }

    fn sha_of(bytes: &[u8]) -> String {
        use sha2::Digest;
        crate::package::store::hex(&sha2::Sha256::digest(bytes))
    }

    /// Serves packs by the end of their URL.
    #[derive(Default)]
    struct Served {
        packs: Vec<(String, Vec<u8>)>,
        asked: std::cell::RefCell<Vec<String>>,
    }

    impl Source for Served {
        fn fetch(&self, url: &str, _limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
            self.asked.borrow_mut().push(url.to_string());
            let (_, bytes) = self.packs.iter().find(|(u, _)| u == url).ok_or("no network")?;
            sink(bytes)
        }
    }

    impl Served {
        fn add(&mut self, url: &str, bytes: Vec<u8>) -> Download {
            let d = Download { url: url.into(), sha256: sha_of(&bytes), size: bytes.len() as u64 };
            self.packs.push((url.into(), bytes));
            d
        }
    }

    struct Copy {
        _dir: tempfile::TempDir,
        root: PathBuf,
        installed: PathBuf,
    }

    /// An installed copy with backends a and b, and settings of a game from long ago beside a.
    fn copy_of_headstart() -> Copy {
        let dir = tempfile::tempdir().unwrap();
        let installed = dir.path().join("app/backend");
        for name in ["a", "b"] {
            let folder = installed.join(name);
            std::fs::create_dir_all(folder.join("host")).unwrap();
            std::fs::write(folder.join("manifest.toml"), manifest(name)).unwrap();
            std::fs::write(folder.join(format!("UniversalHeadTracking.{name}.dll")), format!("released {name}")).unwrap();
            std::fs::write(folder.join("host/Host.dll"), "host").unwrap();
        }
        std::fs::write(installed.join("a/UniversalHeadTracking.Old.ini"), "[General]\n").unwrap();
        Copy { root: dir.path().join("content"), installed, _dir: dir }
    }

    fn profiles_of(names: &[&str]) -> Vec<u8> {
        let mut files = Vec::new();
        for n in names {
            files.push((format!("{n}/manifest.toml"), manifest(n)));
        }
        pack::tests::pack_of(&files.iter().map(|(p, b)| (p.as_str(), b.as_slice())).collect::<Vec<_>>())
    }

    fn content(revision: u64, profiles: Download, engines: Option<Download>) -> Content {
        Content { app: "0.0.6".into(), revision, profiles, engines }
    }

    fn installed_from(served: &Served, copy: &Copy, c: &Content) -> Result<(Set, Backends), Failed> {
        let before = active(&copy.root, "0.0.6", &copy.installed).unwrap();
        install(served, &copy.root, c, &copy.installed, before.as_ref(), || (), &mut |_| {})
    }

    fn read(path: PathBuf) -> String {
        std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
    }

    #[test]
    fn a_set_without_engines_takes_the_installed_ones_of_the_backends_it_has() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        // Backend b's last game was pulled, so the release has no b.
        let c = content(1, served.add("p1", profiles_of(&["a"])), None);
        let (set, backends) = installed_from(&served, &copy, &c).unwrap();
        assert_eq!(backends.list.iter().map(|b| b.name.as_str()).collect::<Vec<_>>(), ["a"]);
        assert!(!set.backend().join("b").exists());
        assert_eq!(read(set.backend().join("a/UniversalHeadTracking.a.dll")), "released a");
        assert_eq!(read(set.backend().join("a/host/Host.dll")), "host");
        assert_eq!(read(set.backend().join("a/UniversalHeadTracking.Old.ini")), "[General]\n");
        assert_eq!(active(&copy.root, "0.0.6", &copy.installed).unwrap(), Some(set.clone()));
        let names: Vec<_> = std::fs::read_dir(&set.dir).unwrap().map(|e| e.unwrap().file_name()).collect();
        assert_eq!(names.len(), 2, "the packs are deleted: {names:?}");
    }

    #[test]
    fn a_set_with_engines_takes_those_and_the_next_copies_them() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        let engines = pack::tests::pack_of(&[("a/UniversalHeadTracking.a.dll", b"new a"), ("c/UniversalHeadTracking.c.dll", b"new c")]);
        let engines = served.add("e1", engines);
        let one = content(1, served.add("p1", profiles_of(&["a", "c"])), Some(engines.clone()));
        let (set, _) = installed_from(&served, &copy, &one).unwrap();
        assert_eq!(read(set.backend().join("a/UniversalHeadTracking.a.dll")), "new a");
        assert_eq!(read(set.backend().join("a/UniversalHeadTracking.Old.ini")), "[General]\n");
        assert!(!set.backend().join("a/host").exists(), "a file the release's engines do not have is not there");
        let two = content(2, served.add("p2", profiles_of(&["c"])), Some(engines));
        let (set, _) = installed_from(&served, &copy, &two).unwrap();
        assert_eq!(read(set.backend().join("c/UniversalHeadTracking.c.dll")), "new c");
        assert_eq!(*served.asked.borrow(), ["p1", "e1", "p2"], "the same engines are not downloaded twice");
        assert_eq!(set.marker.revision, 2);
    }

    #[test]
    fn a_backend_that_goes_and_comes_back_takes_its_engines_with_it() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        let engines = served.add("e1", pack::tests::pack_of(&[("a/UniversalHeadTracking.a.dll", b"new a"), ("b/UniversalHeadTracking.b.dll", b"new b")]));
        // A copy that starts at the revision that pulled b, with engines made before it.
        let pulled = content(2, served.add("p2", profiles_of(&["a"])), Some(engines.clone()));
        let (set, _) = installed_from(&served, &copy, &pulled).unwrap();
        assert!(!set.backend().join("b").exists());
        let back = content(3, served.add("p3", profiles_of(&["a", "b"])), Some(engines));
        let (set, _) = installed_from(&served, &copy, &back).unwrap();
        assert_eq!(read(set.backend().join("b/UniversalHeadTracking.b.dll")), "new b");
        assert_eq!(*served.asked.borrow(), ["p2", "e1", "p3", "e1"]);
    }

    #[test]
    fn a_set_that_will_not_do_never_takes_a_good_one_s_place() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        let good = content(1, served.add("p1", profiles_of(&["a"])), None);
        let (set, _) = installed_from(&served, &copy, &good).unwrap();
        // A backend with no DLL anywhere, a profile that does not parse, and one whose settings do not.
        let odd = |path: &str, text: &str| pack::tests::pack_of(&[("a/manifest.toml", &manifest("a")), (path, text.as_bytes())]);
        for (n, bad) in [profiles_of(&["a", "z"]), odd("a/profiles/x.toml", "[game"), odd("a/profiles/x.toml", &format!("{PROFILE}[hotkeys]\ntoggle = 1\n")), b"junk".to_vec()].into_iter().enumerate() {
            let c = content(2, served.add(&format!("bad{n}"), bad), None);
            let Err(Failed::Bad(why)) = installed_from(&served, &copy, &c) else { panic!("{n} was taken") };
            assert!(n != 2 || why.to_string().contains("toggle"), "{why}");
            assert_eq!(active(&copy.root, "0.0.6", &copy.installed).unwrap(), Some(set.clone()));
        }
        let gone = content(2, Download { url: "nowhere".into(), sha256: "a".repeat(64), size: 1 }, None);
        assert!(matches!(installed_from(&served, &copy, &gone), Err(Failed::Later(_))));
        // Another file under the pack's name.
        let mut swapped = served.add("swapped", profiles_of(&["a"]));
        swapped.sha256 = "b".repeat(64);
        assert!(matches!(installed_from(&served, &copy, &content(2, swapped, None)), Err(Failed::Later(_))));
        assert_eq!(std::fs::read_dir(&copy.root).unwrap().count(), 1, "nothing half made is left");
    }

    #[test]
    fn a_set_is_only_for_the_version_and_the_copy_it_was_made_for() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        let c = content(1, served.add("p1", profiles_of(&["a"])), None);
        installed_from(&served, &copy, &c).unwrap();
        assert_eq!(active(&copy.root, "0.0.7", &copy.installed).unwrap(), None);
        assert_eq!(active(&copy.root, "0.0", &copy.installed).unwrap(), None);
        let development = copy.root.with_file_name("target").join("backend");
        std::fs::create_dir_all(&development).unwrap();
        assert_eq!(active(&copy.root, "0.0.6", &development).unwrap(), None);
        // The same folder, spelt another way.
        let spelt = copy.installed.join("..").join("backend");
        assert!(active(&copy.root, "0.0.6", &spelt).unwrap().is_some());
    }

    #[test]
    fn the_webcam_tracker_is_there_only_whole_and_an_older_one_is_deleted() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("content");
        let mut served = Served::default();
        let bytes = pack::tests::pack_of(&[("onnxruntime.dll", b"library"), ("models/headshot/a.onnx", b"model")]);
        let pack = served.add("webcam", bytes);
        let cut = Download { sha256: "c".repeat(64), ..pack.clone() };
        assert!(install_webcam(&served, &root, &cut, &mut |_| {}).is_err());
        assert!(!webcam_dir(&root, &cut).exists());
        let mut got = 0;
        install_webcam(&served, &root, &pack, &mut |n| got += n).unwrap();
        assert_eq!(got, pack.size);
        std::fs::remove_file(webcam_dir(&root, &pack).join("onnxruntime.dll")).unwrap();
        install_webcam(&served, &root, &pack, &mut |_| {}).unwrap();
        assert_eq!(read(webcam_dir(&root, &pack).join("onnxruntime.dll")), "library");
        assert_eq!(read(webcam_dir(&root, &pack).join("models/headshot/a.onnx")), "model");
        let carried = dir.path().join("webcam.pack");
        std::fs::write(&carried, pack::tests::pack_of(&[("onnxruntime.dll", b"library"), ("models/headshot/a.onnx", b"model")])).unwrap();
        std::fs::remove_dir_all(webcam_dir(&root, &pack)).unwrap();
        install_webcam(&crate::package::store::OnDisk(&carried), &root, &pack, &mut |_| {}).unwrap();
        assert_eq!(read(webcam_dir(&root, &pack).join("models/headshot/a.onnx")), "model");
        std::fs::write(&carried, "another version's").unwrap();
        std::fs::remove_dir_all(webcam_dir(&root, &pack)).unwrap();
        assert!(install_webcam(&crate::package::store::OnDisk(&carried), &root, &pack, &mut |_| {}).is_err());
        install_webcam(&served, &root, &pack, &mut |_| {}).unwrap();
        std::fs::create_dir_all(root.join("webcam-old/models")).unwrap();
        std::fs::create_dir_all(root.join("0.0.6-r1")).unwrap();
        tidy_webcams(&root, &pack).unwrap();
        let mut left: Vec<_> = std::fs::read_dir(&root).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        left.sort();
        assert_eq!(left, ["0.0.6-r1".to_string(), format!("webcam-{}", pack.sha256)]);
    }

    #[test]
    fn the_highest_revision_is_used_and_tidying_leaves_it_and_the_webcam_s() {
        let copy = copy_of_headstart();
        let mut served = Served::default();
        for r in [9, 10] {
            let c = content(r, served.add(&format!("p{r}"), profiles_of(&["a"])), None);
            installed_from(&served, &copy, &c).unwrap();
        }
        std::fs::create_dir_all(copy.root.join(".part-0.0.6-r11")).unwrap();
        std::fs::create_dir_all(copy.root.join("webcam-abc")).unwrap();
        let set = active(&copy.root, "0.0.6", &copy.installed).unwrap().unwrap();
        assert_eq!(set.marker.revision, 10);
        tidy(&copy.root, Some(&set.dir)).unwrap();
        let mut left: Vec<_> = std::fs::read_dir(&copy.root).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        left.sort();
        assert_eq!(left, ["0.0.6-r10", "webcam-abc"]);
    }
}
