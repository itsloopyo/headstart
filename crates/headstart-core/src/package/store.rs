// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The package store, `%LocalAppData%\com.cameraunlock.desktop\packages`:
//!
//! - `blobs\<sha256>`: every file downloaded, by its hash, so a file two versions share is
//!   downloaded once.
//! - `<id>\<version>\`: a version, its files hard linked from `blobs`. It is built as
//!   `<id>\.part-<version>` and renamed in whole, so a version folder that exists is complete.
//! - `<id>\current`, `<id>\previous`: one line each, the version loaded next and the one
//!   before it, kept for going back.
//! - `<id>\.dev-current`, `<id>\.dev-previous`: the same two for the package's dev build, which
//!   a development build of the app keeps beside the released one (`Line`). Both share every
//!   file. The names start with a dot, which no version does.
//! - `.lock`: held by whichever Headstart has the store open; another waits for it.

use std::collections::BTreeSet;
use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use super::{check_id, check_version, version_dir, Entry, Manifest, Release, BLOBS, MANIFEST_FILE};
use crate::Error;

/// Where downloads come from: the web, or a test's files.
pub trait Source {
    /// Hands the body at `url` to `sink`, refusing one over `limit` bytes.
    fn fetch(&self, url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String>;
}

/// The web, through [`crate::net`].
pub struct Web;

impl Source for Web {
    fn fetch(&self, url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
        let rest = url.strip_prefix("https://").ok_or_else(|| format!("{url} is not an https URL"))?;
        let (host, path) = rest.split_at(rest.find('/').ok_or_else(|| format!("{url} names no path"))?);
        let head = crate::net::get_into(host, path, limit, sink)?;
        match head.status {
            200 => Ok(()),
            status => Err(format!("{url} answered {status}")),
        }
    }
}

/// One file, whatever is asked for, where an installer carried a download.
pub struct OnDisk<'a>(pub &'a Path);

impl Source for OnDisk<'_> {
    fn fetch(&self, _url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
        let failed = |e: std::io::Error| format!("reading {}: {e}", self.0.display());
        let mut file = File::open(self.0).map_err(failed)?.take(limit + 1);
        let mut chunk = vec![0; 1 << 16];
        let mut left = limit;
        loop {
            let n = file.read(&mut chunk).map_err(failed)?;
            if n == 0 {
                return Ok(());
            }
            left = left.checked_sub(n as u64).ok_or_else(|| format!("{} is over {limit} bytes", self.0.display()))?;
            sink(&chunk[..n])?;
        }
    }
}

/// How far a download has got, in bytes, over everything it has to fetch.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Progress {
    pub done: u64,
    pub total: u64,
}

/// A version of a package in the store.
#[derive(Debug, Clone, PartialEq)]
pub struct Installed {
    pub dir: PathBuf,
    pub manifest: Manifest,
}

/// Which of a package's two current versions is meant. A development build of the app keeps
/// a package's dev build beside its released one, each with a current and a previous version
/// of its own, so neither is ever loaded for the other.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Line {
    /// The released package: `current` and `previous`.
    Released,
    /// The package's dev build: `.dev-current` and `.dev-previous`.
    Development,
}

impl Line {
    fn current(self) -> &'static str {
        match self {
            Line::Released => "current",
            Line::Development => ".dev-current",
        }
    }

    fn previous(self) -> &'static str {
        match self {
            Line::Released => "previous",
            Line::Development => ".dev-previous",
        }
    }
}

/// The hashes of a kept version's files, read from its manifest whatever else that holds:
/// another build of Headstart may keep a version whose manifest this one cannot read in full,
/// and its files must still not be deleted.
#[derive(serde::Deserialize)]
struct KeptManifest {
    #[serde(rename = "file")]
    files: Vec<KeptFile>,
}

#[derive(serde::Deserialize)]
struct KeptFile {
    sha256: String,
}

/// Downloads `url` to `part` and renames it to `to` only once it is `size` bytes with hash
/// `sha256`. `progress` is told the length of each piece as it is written.
pub(crate) fn fetch_checked(source: &dyn Source, url: &str, part: &Path, to: &Path, sha256: &str, size: u64, progress: &mut dyn FnMut(u64)) -> Result<(), Error> {
    remove_if_there(part)?;
    let mut file = OpenOptions::new().write(true).create_new(true).open(part).map_err(io(format!("making {}", part.display())))?;
    let mut hasher = Sha256::new();
    let mut got = 0u64;
    let fetched = source.fetch(url, size, &mut |chunk| {
        hasher.update(chunk);
        got += chunk.len() as u64;
        progress(chunk.len() as u64);
        file.write_all(chunk).map_err(|e| format!("writing {}: {e}", part.display()))
    });
    let checked = fetched.map_err(Error::Invalid).and_then(|()| {
        let sha = hex(&hasher.finalize());
        if got != size || sha != sha256 {
            return Err(Error::Invalid(format!("{url} sent {got} bytes with sha256 {sha}, where {size} bytes with sha256 {sha256} were named")));
        }
        file.sync_all().map_err(io(format!("flushing {}", part.display())))?;
        drop(file);
        std::fs::rename(part, to).map_err(io(format!("renaming {} to {}", part.display(), to.display())))
    });
    if let Err(e) = checked {
        // What was written is not the file; the download is tried afresh next time.
        if let Err(gone) = remove_if_there(part) {
            return Err(Error::Invalid(format!("{e}; and {gone}")));
        }
        return Err(e);
    }
    Ok(())
}

pub struct Store {
    root: PathBuf,
    /// Windows lets the lock go when this handle closes, so a Headstart that dies frees it too.
    _lock: File,
}

pub(crate) fn io(what: String) -> impl FnOnce(std::io::Error) -> Error {
    move |source| Error::Io { what, source }
}

pub(crate) fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// A one-line file's line, or None when there is no file.
fn read_line(path: &Path) -> Result<Option<String>, Error> {
    match std::fs::read_to_string(path) {
        Ok(text) => Ok(Some(text.trim().to_string())),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(Error::Io { what: format!("reading {}", path.display()), source: e }),
    }
}

/// Writes `bytes` to a new file at `path` and flushes it to disk.
pub(crate) fn write_new(path: &Path, bytes: &[u8]) -> Result<(), Error> {
    let mut file = OpenOptions::new().write(true).create_new(true).open(path).map_err(io(format!("making {}", path.display())))?;
    file.write_all(bytes).map_err(io(format!("writing {}", path.display())))?;
    file.sync_all().map_err(io(format!("flushing {}", path.display())))
}

/// Deletes `path` if it is there.
pub(crate) fn remove_if_there(path: &Path) -> Result<(), Error> {
    let gone = if path.is_dir() { std::fs::remove_dir_all(path) } else { std::fs::remove_file(path) };
    match gone {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(Error::Io { what: format!("deleting {}", path.display()), source: e }),
    }
}

/// Writes `text` beside `path` and renames it over `path`, so a reader sees the old or the new.
pub(crate) fn replace(path: &Path, text: &str) -> Result<(), Error> {
    let part = path.with_extension("part");
    remove_if_there(&part)?;
    write_new(&part, text.as_bytes())?;
    std::fs::rename(&part, path).map_err(io(format!("renaming {} to {}", part.display(), path.display())))
}

impl Store {
    /// Opens the store at `root`, waiting while another Headstart has it open; `waiting` is told
    /// when it has to, and an error from it is returned instead of waiting. Open it once in a
    /// process: a second open waits for the first to be dropped.
    pub fn open(root: PathBuf, waiting: &mut dyn FnMut() -> Result<(), Error>) -> Result<Store, Error> {
        std::fs::create_dir_all(&root).map_err(io(format!("making {}", root.display())))?;
        // `prune` deletes every folder in the root it does not know, so a folder that holds
        // something else must never be taken for a store.
        // Listed before .lock is looked for: another Headstart opening the same new store makes
        // .lock between the two, and must not be refused for it.
        let holds_something = std::fs::read_dir(&root).map_err(io(format!("listing {}", root.display())))?.next().is_some();
        if holds_something && !root.join(".lock").is_file() {
            return Err(Error::Invalid(format!(
                "{} is not a package store: it holds files and no .lock. Give an empty folder, or one a store was made in",
                root.display()
            )));
        }
        let lock = super::lock(&root.join(".lock"), waiting)?;
        Ok(Store { root, _lock: lock })
    }

    pub fn root(&self) -> &Path {
        &self.root
    }

    fn blob(&self, sha256: &str) -> PathBuf {
        self.root.join(BLOBS).join(sha256)
    }

    /// Whether `blobs` holds this hash at this size. A blob is renamed in only once checked,
    /// so its size is enough to tell a blob from a file put there by something else.
    fn has_blob(&self, sha256: &str, size: u64) -> bool {
        std::fs::metadata(self.blob(sha256)).is_ok_and(|m| m.is_file() && m.len() == size)
    }

    /// The file with this hash and size in `blobs`, downloaded from `url` if it is not there.
    /// The bytes go to `<sha256>.part` and are renamed in only once their hash matches.
    fn fetch_blob(&self, source: &dyn Source, url: &str, sha256: &str, size: u64, progress: &mut dyn FnMut(u64)) -> Result<PathBuf, Error> {
        let blob = self.blob(sha256);
        if self.has_blob(sha256, size) {
            return Ok(blob);
        }
        remove_if_there(&blob)?;
        let dir = self.root.join(BLOBS);
        std::fs::create_dir_all(&dir).map_err(io(format!("making {}", dir.display())))?;
        fetch_checked(source, url, &blob.with_extension("part"), &blob, sha256, size, progress)?;
        Ok(blob)
    }

    /// Whether the version folder `dir` holds every file `manifest` lists, at its size.
    fn complete(dir: &Path, manifest: &Manifest) -> bool {
        manifest.files.iter().all(|f| std::fs::metadata(dir.join(&f.path)).is_ok_and(|m| m.is_file() && m.len() == f.size))
    }

    /// Whether the version folder `dir`, which is there, holds the build whose manifest is
    /// `text` whole. A folder holding another build of `id` `version` is refused.
    fn whole(dir: &Path, text: &str, manifest: &Manifest, id: &str, version: &str) -> Result<bool, Error> {
        let file = dir.join(MANIFEST_FILE);
        let have = match std::fs::read_to_string(&file) {
            Ok(have) => have,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(false),
            Err(e) => return Err(io(format!("reading {}", file.display()))(e)),
        };
        if have != text {
            return Err(Error::Invalid(format!(
                "{} already holds {id} {version} with another manifest than the catalog's: a version is one build, and is not rebuilt as another",
                dir.display()
            )));
        }
        Ok(Self::complete(dir, manifest))
    }

    /// Downloads `release` of `entry` into the store, unless it is there, and returns it. Every
    /// file is checked against the manifest's hash, and the manifest against the catalog's.
    /// `progress` hears every chunk downloaded; files the store already holds are not counted.
    pub fn install(&self, source: &dyn Source, entry: &Entry, release: &Release, progress: &mut dyn FnMut(Progress)) -> Result<Installed, Error> {
        let pointer = &release.manifest;
        let mut done = 0u64;
        let mut total = if self.has_blob(&pointer.sha256, pointer.size) { 0 } else { pointer.size };
        let manifest_blob = self.fetch_blob(source, &pointer.url, &pointer.sha256, pointer.size, &mut |n| {
            done += n;
            progress(Progress { done, total });
        })?;
        let text = std::fs::read_to_string(&manifest_blob).map_err(io(format!("reading {}", manifest_blob.display())))?;
        let manifest = Manifest::parse(&text, entry, &release.version)?;
        if let Some(why) = manifest.held_back() {
            return Err(Error::Invalid(why));
        }

        let dir = version_dir(&self.root, &entry.id, &release.version);
        let damaged = dir.is_dir();
        if damaged && Self::whole(&dir, &text, &manifest, &entry.id, &release.version)? {
            return Ok(Installed { dir, manifest });
        }
        // A folder that is there and not whole was changed by something other than Headstart:
        // it is built again from the blobs beside it, and swapped in only once the new one is.

        let missing: BTreeSet<(&str, u64)> =
            manifest.files.iter().filter(|f| !self.has_blob(&f.sha256, f.size)).map(|f| (f.sha256.as_str(), f.size)).collect();
        total += missing.iter().map(|(_, size)| size).sum::<u64>();
        let mut blobs = Vec::with_capacity(manifest.files.len());
        for f in &manifest.files {
            blobs.push(self.fetch_blob(source, &f.url, &f.sha256, f.size, &mut |n| {
                done += n;
                progress(Progress { done, total });
            })?);
        }

        let part = self.root.join(&entry.id).join(format!(".part-{}", release.version));
        Self::build(&part, &manifest, &blobs, &text)?;
        let trash = self.root.join(&entry.id).join(format!(".trash-{}", release.version));
        if damaged {
            remove_if_there(&trash)?;
            std::fs::rename(&dir, &trash).map_err(io(format!("renaming {} to {}", dir.display(), trash.display())))?;
        }
        std::fs::rename(&part, &dir).map_err(io(format!("renaming {} to {}", part.display(), dir.display())))?;
        if damaged {
            // A trash folder that cannot be deleted yet is left for prune, which reports it.
            let _ = remove_if_there(&trash);
        }
        Ok(Installed { dir, manifest })
    }

    /// Builds a version in the folder `part`: every file `manifest` lists, hard linked from its
    /// blob in `blobs`, and the manifest's own `text`.
    fn build(part: &Path, manifest: &Manifest, blobs: &[PathBuf], text: &str) -> Result<(), Error> {
        remove_if_there(part)?;
        for (f, blob) in manifest.files.iter().zip(blobs) {
            let to = part.join(&f.path);
            let parent = to.parent().expect("a package file is inside the version folder");
            std::fs::create_dir_all(parent).map_err(io(format!("making {}", parent.display())))?;
            std::fs::hard_link(blob, &to).map_err(io(format!("linking {} to {}", to.display(), blob.display())))?;
        }
        std::fs::create_dir_all(part).map_err(io(format!("making {}", part.display())))?;
        write_new(&part.join(MANIFEST_FILE), text.as_bytes())
    }

    /// A version named in one of `<id>`'s pointer files, checked as the catalog's are.
    fn pointer(&self, id: &str, name: &str) -> Result<Option<String>, Error> {
        check_id(id, "package")?;
        let path = self.root.join(id).join(name);
        let Some(version) = read_line(&path)? else { return Ok(None) };
        check_version(&version, &path.display().to_string())?;
        Ok(Some(version))
    }

    /// The version of `entry` Headstart loads next on `line`, None before one is made current
    /// there. When the catalog lists that version, its manifest must be the one the catalog
    /// signed.
    pub fn current(&self, entry: &Entry, line: Line) -> Result<Option<Installed>, Error> {
        let Some(version) = self.pointer(&entry.id, line.current())? else {
            return Ok(None);
        };
        let dir = version_dir(&self.root, &entry.id, &version);
        let file = dir.join(MANIFEST_FILE);
        let text = match std::fs::read_to_string(&file) {
            Ok(t) => t,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                let again = match line {
                    Line::Development => "download it again from its dev build's tile in the development build".to_string(),
                    Line::Released => format!("run 'headstart-cli package install {}' to download it again", entry.id),
                };
                return Err(Error::Invalid(format!("{} {version} is current, and {} is gone: {again}", entry.id, file.display())));
            }
            Err(e) => return Err(Error::Io { what: format!("reading {}, the current version's manifest", file.display()), source: e }),
        };
        let listed = [&entry.channels.stable, &entry.channels.dev].into_iter().flatten().find(|r| r.version == version);
        if let Some(release) = listed {
            let sha = hex(&Sha256::digest(text.as_bytes()));
            if sha != release.manifest.sha256 {
                return Err(Error::Invalid(format!(
                    "{} has sha256 {sha}, and the catalog signed {} for {} {version}: it was not installed from this catalog",
                    file.display(),
                    release.manifest.sha256,
                    entry.id
                )));
            }
        }
        let manifest = Manifest::parse(&text, entry, &version)?;
        if let Some(why) = manifest.held_back() {
            return Err(Error::Invalid(why));
        }
        Ok(Some(Installed { manifest, dir }))
    }

    /// Makes `version` of `id`, already in the store, the one loaded next on `line`. The
    /// version it replaces there becomes that line's previous one.
    pub fn make_current(&self, id: &str, version: &str, line: Line) -> Result<(), Error> {
        check_id(id, "package")?;
        check_version(version, id)?;
        let dir = version_dir(&self.root, id, version);
        if !dir.join(MANIFEST_FILE).is_file() {
            return Err(Error::Invalid(format!("{id} {version} is not in the store ({} holds no manifest)", dir.display())));
        }
        let folder = self.root.join(id);
        let current = folder.join(line.current());
        if let Some(was) = self.pointer(id, line.current())? {
            if was == version {
                return Ok(());
            }
            replace(&folder.join(line.previous()), &format!("{was}\n"))?;
        }
        replace(&current, &format!("{version}\n"))
    }

    /// Goes back to `id`'s previous version on `line`, with no download.
    pub fn roll_back(&self, id: &str, line: Line) -> Result<String, Error> {
        let previous = self.pointer(id, line.previous())?.ok_or_else(|| Error::Invalid(format!("{id} has no previous version to go back to")))?;
        self.make_current(id, &previous, line)?;
        Ok(previous)
    }

    /// Deletes every version but each package's current and previous on either line, and
    /// every blob no kept version uses. A version is renamed
    /// to `.trash-<version>` before it is deleted, so one half deleted never passes for a
    /// version. One a running game holds open cannot be renamed and is left whole, its blobs
    /// with it; what could not be deleted is returned, worded, and is tried again next time.
    pub fn prune(&self) -> Result<Vec<String>, Error> {
        let mut kept_blobs = BTreeSet::new();
        let mut failed = Vec::new();
        for package in std::fs::read_dir(&self.root).map_err(io(format!("listing {}", self.root.display())))? {
            let package = package.map_err(io(format!("listing {}", self.root.display())))?.path();
            if !package.is_dir() || package.file_name().is_some_and(|n| n == BLOBS) {
                continue;
            }
            Self::prune_package(&package, &mut kept_blobs, &mut failed)?;
        }
        self.prune_blobs(&kept_blobs, &mut failed)?;
        Ok(failed)
    }

    /// Deletes what was downloaded of `id` on `line`: its current and previous versions there,
    /// and every file no other kept version uses. The package's other line keeps its own.
    /// What could not be deleted is returned as `prune` returns it.
    pub fn delete(&self, id: &str, line: Line) -> Result<Vec<String>, Error> {
        check_id(id, "package")?;
        let folder = self.root.join(id);
        Self::forget(&folder, &[line])?;
        let mut failed = self.prune()?;
        if let Err(e) = Self::remove_if_empty(&folder) {
            failed.push(e.to_string());
        }
        Ok(failed)
    }

    /// Deletes every version of every package, and every downloaded file. What could not be
    /// deleted is returned as `prune` returns it.
    pub fn delete_all(&self) -> Result<Vec<String>, Error> {
        let mut folders = Vec::new();
        for package in std::fs::read_dir(&self.root).map_err(io(format!("listing {}", self.root.display())))? {
            let package = package.map_err(io(format!("listing {}", self.root.display())))?.path();
            if package.is_dir() && package.file_name().is_some_and(|n| n != BLOBS) {
                Self::forget(&package, &[Line::Released, Line::Development])?;
                folders.push(package);
            }
        }
        let mut failed = self.prune()?;
        for folder in &folders {
            if let Err(e) = Self::remove_if_empty(folder) {
                failed.push(e.to_string());
            }
        }
        Ok(failed)
    }

    /// The bytes every downloaded file takes on disk. A file two versions share is counted once.
    pub fn size(&self) -> Result<u64, Error> {
        let blobs = self.root.join(BLOBS);
        let listed = match std::fs::read_dir(&blobs) {
            Ok(listed) => listed,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(0),
            Err(e) => return Err(io(format!("listing {}", blobs.display()))(e)),
        };
        let mut bytes = 0;
        for blob in listed {
            let blob = blob.map_err(io(format!("listing {}", blobs.display())))?;
            bytes += blob.metadata().map_err(io(format!("reading the size of {}", blob.path().display())))?.len();
        }
        Ok(bytes)
    }

    /// Deletes the pointer files of `lines` in the package folder `folder`, so `prune` keeps
    /// none of the versions they named.
    fn forget(folder: &Path, lines: &[Line]) -> Result<(), Error> {
        for line in lines {
            remove_if_there(&folder.join(line.current()))?;
            remove_if_there(&folder.join(line.previous()))?;
        }
        Ok(())
    }

    /// Deletes the package folder `folder` once nothing is left in it.
    fn remove_if_empty(folder: &Path) -> Result<(), Error> {
        let mut inside = match std::fs::read_dir(folder) {
            Ok(inside) => inside,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
            Err(e) => return Err(io(format!("listing {}", folder.display()))(e)),
        };
        if inside.next().is_none() {
            std::fs::remove_dir(folder).map_err(io(format!("deleting {}", folder.display())))?;
        }
        Ok(())
    }

    /// Deletes every version in the folder `package` that none of its pointer files names. The
    /// blobs of those kept go into `kept_blobs`.
    fn prune_package(package: &Path, kept_blobs: &mut BTreeSet<String>, failed: &mut Vec<String>) -> Result<(), Error> {
        let keep: Vec<String> = [Line::Released, Line::Development]
            .iter()
            .flat_map(|line| [line.current(), line.previous()])
            .filter_map(|name| read_line(&package.join(name)).transpose())
            .collect::<Result<_, _>>()?;
        for version in std::fs::read_dir(package).map_err(io(format!("listing {}", package.display())))? {
            let version = version.map_err(io(format!("listing {}", package.display())))?.path();
            if !version.is_dir() {
                continue;
            }
            let name = version.file_name().unwrap_or_default().to_string_lossy().into_owned();
            if keep.contains(&name) {
                Self::keep_blobs(&version, kept_blobs)?;
                continue;
            }
            let trash = if name.starts_with(".trash-") {
                version
            } else {
                let trash = package.join(format!(".trash-{name}"));
                let moved = remove_if_there(&trash).and_then(|()| {
                    std::fs::rename(&version, &trash).map_err(io(format!("renaming {} to {}", version.display(), trash.display())))
                });
                if let Err(e) = moved {
                    failed.push(e.to_string());
                    // Left whole, so its files stay counted and a later delete finds them.
                    if let Err(e) = Self::keep_blobs(&version, kept_blobs) {
                        failed.push(e.to_string());
                    }
                    continue;
                }
                trash
            };
            if let Err(e) = remove_if_there(&trash) {
                failed.push(e.to_string());
            }
        }
        Ok(())
    }

    /// Adds the blobs of the version in the folder `version` to `kept_blobs`: its files' and its
    /// manifest's.
    fn keep_blobs(version: &Path, kept_blobs: &mut BTreeSet<String>) -> Result<(), Error> {
        let file = version.join(MANIFEST_FILE);
        let text = std::fs::read_to_string(&file).map_err(io(format!("reading {}", file.display())))?;
        let m: KeptManifest = toml::from_str(&text).map_err(|e| Error::Invalid(format!("{} does not parse: {e}", file.display())))?;
        kept_blobs.extend(m.files.into_iter().map(|f| f.sha256));
        kept_blobs.extend(std::iter::once(hex(&Sha256::digest(text.as_bytes()))));
        Ok(())
    }

    /// Deletes every blob that is not in `kept_blobs`.
    fn prune_blobs(&self, kept_blobs: &BTreeSet<String>, failed: &mut Vec<String>) -> Result<(), Error> {
        let blobs = self.root.join(BLOBS);
        if blobs.is_dir() {
            for blob in std::fs::read_dir(&blobs).map_err(io(format!("listing {}", blobs.display())))? {
                let blob = blob.map_err(io(format!("listing {}", blobs.display())))?.path();
                let name = blob.file_name().unwrap_or_default().to_string_lossy().into_owned();
                if !kept_blobs.contains(&name) {
                    if let Err(e) = remove_if_there(&blob) {
                        failed.push(e.to_string());
                    }
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::super::{Catalog, Channel};
    use super::*;
    use std::cell::RefCell;
    use std::collections::BTreeMap;

    /// Files by URL, counting what was fetched.
    #[derive(Default)]
    struct Files {
        by_url: BTreeMap<String, Vec<u8>>,
        fetched: RefCell<Vec<String>>,
    }

    impl Source for Files {
        fn fetch(&self, url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
            self.fetched.borrow_mut().push(url.to_string());
            let body = self.by_url.get(url).ok_or_else(|| format!("{url} answered 404"))?;
            if body.len() as u64 > limit {
                return Err(format!("{url} sent more than {limit} bytes"));
            }
            body.chunks(2).try_for_each(sink)
        }
    }

    fn sha(bytes: &[u8]) -> String {
        hex(&Sha256::digest(bytes))
    }

    const BASE: &str = "https://github.com/itsloopyo/zomboid/releases/download";

    /// A release with a code jar and an art jar, and the catalog listing it.
    fn release(files: &mut Files, version: &str, code: &[u8], art: &[u8]) -> Catalog {
        let mut manifest = format!("schema = 1\nid = \"zomboid\"\nversion = \"{version}\"\nkind = \"java-agent\"\ninterface = 1\n");
        for (path, url, body) in [("Mod.jar", format!("{BASE}/v{version}/Mod.jar"), code), ("art/Art.jar", format!("{BASE}/v{version}/Art-{}.jar", &sha(art)[..12]), art)] {
            manifest += &format!("\n[[file]]\npath = \"{path}\"\nurl = \"{url}\"\nsha256 = \"{}\"\nsize = {}\n", sha(body), body.len());
            files.by_url.insert(url, body.to_vec());
        }
        manifest += "\n[java_agent]\njar = \"Mod.jar\"\n";
        let url = format!("{BASE}/v{version}/cameraunlock-package.toml");
        let catalog = format!(
            r#"{{"schema": 1, "sequence": 1, "packages": [{{"id": "zomboid", "repo": "itsloopyo/zomboid", "name": "Z",
                "game": {{"name": "PZ", "exe": "PZ.exe"}}, "kind": "java-agent",
                "channels": {{"stable": {{"version": "{version}", "manifest": {{"url": "{url}", "sha256": "{}", "size": {}}}}}}}}}]}}"#,
            sha(manifest.as_bytes()),
            manifest.len()
        );
        files.by_url.insert(url, manifest.into_bytes());
        Catalog::parse(&catalog).unwrap()
    }

    fn install(store: &Store, files: &Files, catalog: &Catalog) -> Result<Installed, Error> {
        let entry = &catalog.packages[0];
        store.install(files, entry, entry.release(Channel::Stable).unwrap(), &mut |_| {})
    }

    #[test]
    fn a_folder_that_holds_other_things_is_not_taken_for_a_store() {
        let tmp = tempfile::tempdir().unwrap();
        let album = tmp.path().join("Photos").join("2019");
        std::fs::create_dir_all(&album).unwrap();
        std::fs::write(album.join("a.jpg"), b"x").unwrap();
        let refused = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).err().expect("a folder of photos was opened as a store").to_string();
        assert!(refused.contains("is not a package store"), "{refused}");
        assert!(album.join("a.jpg").is_file());
        assert!(!tmp.path().join(".lock").exists());

        let empty = tempfile::tempdir().unwrap();
        drop(Store::open(empty.path().to_path_buf(), &mut || Ok(())).unwrap());
        std::fs::create_dir_all(empty.path().join("zomboid")).unwrap();
        Store::open(empty.path().to_path_buf(), &mut || Ok(())).unwrap();
    }

    #[test]
    fn installs_a_version_with_its_files_by_name_and_makes_it_current() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"code-1", b"art-art-art");
        let mut seen = Vec::new();
        let entry = &catalog.packages[0];
        let got = store.install(&files, entry, entry.release(Channel::Stable).unwrap(), &mut |p| seen.push(p)).unwrap();
        assert_eq!(std::fs::read(got.dir.join("Mod.jar")).unwrap(), b"code-1");
        assert_eq!(std::fs::read(got.dir.join("art/Art.jar")).unwrap(), b"art-art-art");
        let last = *seen.last().unwrap();
        assert_eq!(last.done, last.total);
        assert!(store.current(entry, Line::Released).unwrap().is_none(), "installing does not make it current");
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();
        assert_eq!(store.current(entry, Line::Released).unwrap().unwrap().dir, got.dir);
    }

    #[test]
    fn a_new_version_downloads_only_what_changed() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let v1 = release(&mut files, "1.0.0", b"code-1", b"art");
        install(&store, &files, &v1).unwrap();
        files.fetched.borrow_mut().clear();
        let v2 = release(&mut files, "1.1.0", b"code-2", b"art");
        install(&store, &files, &v2).unwrap();
        let fetched = files.fetched.borrow().clone();
        assert_eq!(fetched.len(), 2, "{fetched:?}");
        assert!(fetched.iter().all(|u| !u.contains("Art-")), "the art was fetched again: {fetched:?}");
        files.fetched.borrow_mut().clear();
        install(&store, &files, &v2).unwrap();
        assert!(files.fetched.borrow().is_empty(), "a version already in the store is not fetched again");
    }

    #[test]
    fn a_file_that_does_not_match_its_hash_is_not_kept() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"code-1", b"art");
        files.by_url.insert(format!("{BASE}/v1.0.0/Mod.jar"), b"code-X".to_vec());
        let e = install(&store, &files, &catalog).unwrap_err().to_string();
        assert!(e.contains("Mod.jar sent 6 bytes with sha256") && e.contains(&sha(b"code-1")), "{e}");
        let blobs: Vec<_> = std::fs::read_dir(tmp.path().join(BLOBS)).unwrap().map(|e| e.unwrap().file_name()).collect();
        assert!(blobs.iter().all(|n| !n.to_string_lossy().ends_with(".part")), "{blobs:?}");
        assert!(!tmp.path().join("zomboid").join("1.0.0").exists());
    }

    #[test]
    fn a_manifest_the_catalog_did_not_sign_is_refused() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"code-1", b"art");
        let url = format!("{BASE}/v1.0.0/cameraunlock-package.toml");
        let mut forged = files.by_url[&url].clone();
        forged[0] = b'#';
        files.by_url.insert(url, forged);
        assert!(install(&store, &files, &catalog).unwrap_err().to_string().contains("sha256"));
    }

    #[test]
    fn rolls_back_and_prunes_all_but_current_and_previous() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        for (v, code) in [("1.0.0", b"c1"), ("1.1.0", b"c2"), ("1.2.0", b"c3")] {
            let c = release(&mut files, v, code, b"art");
            install(&store, &files, &c).unwrap();
            store.make_current("zomboid", v, Line::Released).unwrap();
        }
        assert!(store.prune().unwrap().is_empty());
        let dir = tmp.path().join("zomboid");
        assert!(!dir.join("1.0.0").exists() && dir.join("1.1.0").is_dir() && dir.join("1.2.0").is_dir());
        assert!(!store.blob(&sha(b"c1")).exists() && store.blob(&sha(b"c2")).is_file() && store.blob(&sha(b"art")).is_file());
        assert_eq!(store.roll_back("zomboid", Line::Released).unwrap(), "1.1.0");
        assert_eq!(read_line(&dir.join("current")).unwrap().as_deref(), Some("1.1.0"));
        assert_eq!(read_line(&dir.join("previous")).unwrap().as_deref(), Some("1.2.0"));
    }

    #[test]
    fn a_development_build_shares_the_files_and_keeps_its_own_current_version() {
        let tmp = tempfile::tempdir().unwrap();
        let mut files = Files::default();
        let stable = release(&mut files, "1.0.0", b"code-1", b"art");
        let entry = &stable.packages[0];
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        install(&store, &files, &stable).unwrap();
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();

        assert!(store.current(entry, Line::Development).unwrap().is_none(), "the released version is not the dev build's");
        files.fetched.borrow_mut().clear();
        let nightly = release(&mut files, "1.0.1-nightly.5", b"code-1", b"art");
        install(&store, &files, &nightly).unwrap();
        let fetched = files.fetched.borrow().clone();
        assert_eq!(fetched.len(), 1, "only the manifest is new: {fetched:?}");
        store.make_current("zomboid", "1.0.1-nightly.5", Line::Development).unwrap();
        let newer = release(&mut files, "1.0.1-nightly.6", b"code-2", b"art");
        install(&store, &files, &newer).unwrap();
        store.make_current("zomboid", "1.0.1-nightly.6", Line::Development).unwrap();
        assert!(store.prune().unwrap().is_empty());
        assert_eq!(store.current(&newer.packages[0], Line::Development).unwrap().unwrap().manifest.version, "1.0.1-nightly.6");

        let package = tmp.path().join("zomboid");
        let line = |name: &str| read_line(&package.join(name)).unwrap();
        assert_eq!(line(".dev-previous").as_deref(), Some("1.0.1-nightly.5"));
        assert_eq!((line("current").as_deref(), line("previous")), (Some("1.0.0"), None), "the released pointers moved");

        // A manifest from a later Headstart, which this one cannot read in full, in a kept version.
        let later = package.join("1.0.1-nightly.6").join(MANIFEST_FILE);
        let text = std::fs::read_to_string(&later).unwrap();
        std::fs::remove_file(&later).unwrap();
        std::fs::write(&later, format!("later = true\n{text}")).unwrap();

        assert_eq!(store.current(entry, Line::Released).unwrap().unwrap().manifest.version, "1.0.0", "the released line still loads its own");
        assert!(store.prune().unwrap().is_empty());
        for kept in ["1.0.0", "1.0.1-nightly.5", "1.0.1-nightly.6"] {
            assert!(package.join(kept).is_dir(), "prune deleted {kept}");
        }
        assert!(tmp.path().join(BLOBS).join(sha(b"code-2")).is_file(), "prune deleted a file only the dev build's version uses");
        assert!(store.roll_back("zomboid", Line::Released).is_err(), "the released line has no previous version");
        assert_eq!(store.roll_back("zomboid", Line::Development).unwrap(), "1.0.1-nightly.5");
        assert_eq!(line("current").as_deref(), Some("1.0.0"), "going back on the dev line moved the released pointer");

        std::fs::remove_dir_all(package.join("1.0.1-nightly.5")).unwrap();
        let gone = store.current(&nightly.packages[0], Line::Development).unwrap_err().to_string();
        assert!(gone.contains("is current, and") && gone.contains("its dev build's tile"), "{gone}");
    }

    #[test]
    fn a_line_goes_to_pre_releases_and_back_to_the_release() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let stable = release(&mut files, "1.0.0", b"code-1", b"art");
        let take = |store: &Store, catalog: &Catalog, files: &Files| {
            install(store, files, catalog).unwrap();
            store.make_current("zomboid", &catalog.packages[0].channels.stable.as_ref().unwrap().version, Line::Released).unwrap();
            assert!(store.prune().unwrap().is_empty());
            files.fetched.borrow_mut().clear();
        };
        take(&store, &stable, &files);
        let first = release(&mut files, "1.0.0-nightly.1", b"code-2", b"art");
        take(&store, &first, &files);
        install(&store, &files, &stable).unwrap();
        assert!(files.fetched.borrow().is_empty(), "going back from the first pre-release downloads nothing");

        let second = release(&mut files, "1.0.0-nightly.2", b"code-3", b"art");
        take(&store, &second, &files);
        install(&store, &files, &stable).unwrap();
        assert_eq!(files.fetched.borrow().len(), 2, "after a second, its manifest and code come again, not the art");
        take(&store, &stable, &files);
        assert_eq!(store.current(&stable.packages[0], Line::Released).unwrap().unwrap().manifest.version, "1.0.0");
    }

    #[test]
    fn deleting_one_line_of_a_package_leaves_the_other_and_what_it_uses() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let old = release(&mut files, "0.9.0", b"code-0", b"art");
        install(&store, &files, &old).unwrap();
        store.make_current("zomboid", "0.9.0", Line::Released).unwrap();
        let stable = release(&mut files, "1.0.0", b"code-1", b"art");
        install(&store, &files, &stable).unwrap();
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();
        let nightly = release(&mut files, "1.0.1-nightly.5", b"code-2", b"art");
        install(&store, &files, &nightly).unwrap();
        store.make_current("zomboid", "1.0.1-nightly.5", Line::Development).unwrap();

        assert!(store.delete("zomboid", Line::Released).unwrap().is_empty());
        let package = tmp.path().join("zomboid");
        assert!(!package.join("1.0.0").exists() && !package.join("0.9.0").exists());
        assert!(!package.join("current").exists() && !package.join("previous").exists());
        assert!(store.current(&stable.packages[0], Line::Released).unwrap().is_none());
        assert_eq!(store.current(&nightly.packages[0], Line::Development).unwrap().unwrap().manifest.version, "1.0.1-nightly.5");
        assert!(!store.blob(&sha(b"code-1")).exists() && !store.blob(&sha(b"code-0")).exists());
        assert!(store.blob(&sha(b"code-2")).is_file() && store.blob(&sha(b"art")).is_file(), "a file the dev build uses was deleted");

        assert!(store.delete("zomboid", Line::Development).unwrap().is_empty());
        assert!(!package.exists(), "the empty package folder was left");
        assert_eq!(std::fs::read_dir(tmp.path().join(BLOBS)).unwrap().count(), 0);
        assert!(store.delete("zomboid", Line::Released).unwrap().is_empty(), "deleting what is not here is not a fault");

        files.fetched.borrow_mut().clear();
        install(&store, &files, &stable).unwrap();
        assert_eq!(files.fetched.borrow().len(), 3, "a deleted version is downloaded in whole again");
    }

    #[test]
    fn deleting_everything_empties_the_store_and_leaves_it_a_store() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let stable = release(&mut files, "1.0.0", b"code-1", b"art");
        install(&store, &files, &stable).unwrap();
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();
        let nightly = release(&mut files, "1.0.1-nightly.5", b"code-2", b"art");
        install(&store, &files, &nightly).unwrap();
        store.make_current("zomboid", "1.0.1-nightly.5", Line::Development).unwrap();
        // A current version whose folder is gone, which nothing but deleting it puts right offline.
        std::fs::create_dir_all(tmp.path().join("other")).unwrap();
        std::fs::write(tmp.path().join("other").join("current"), "2.0.0\n").unwrap();

        assert_eq!(store.size().unwrap(), std::fs::read_dir(tmp.path().join(BLOBS)).unwrap().map(|e| e.unwrap().metadata().unwrap().len()).sum::<u64>());
        assert!(store.size().unwrap() > 0);
        assert!(store.delete_all().unwrap().is_empty());
        assert_eq!(store.size().unwrap(), 0);
        let left: Vec<_> = std::fs::read_dir(tmp.path()).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        assert!(left.iter().all(|n| n == ".lock" || n == BLOBS), "{left:?}");
        assert_eq!(std::fs::read_dir(tmp.path().join(BLOBS)).unwrap().count(), 0);
        drop(store);
        Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
    }

    // Windows only: a Linux file stays deletable while it is open.
    #[cfg(windows)]
    #[test]
    fn a_version_a_game_holds_open_is_reported_and_left_whole() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let stable = release(&mut files, "1.0.0", b"code-1", b"art");
        let dir = install(&store, &files, &stable).unwrap().dir;
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();
        let before = store.size().unwrap();
        // Opened so that no other handle may delete or rename it.
        let held = std::os::windows::fs::OpenOptionsExt::share_mode(OpenOptions::new().read(true), 1).open(dir.join("Mod.jar")).unwrap();
        let failed = store.delete("zomboid", Line::Released).unwrap();
        assert!(!failed.is_empty());
        assert_eq!(std::fs::read(dir.join("Mod.jar")).unwrap(), b"code-1");
        assert!(store.current(&stable.packages[0], Line::Released).unwrap().is_none());
        assert_eq!(store.size().unwrap(), before, "the files of a version left whole were deleted from blobs");
        files.fetched.borrow_mut().clear();
        install(&store, &files, &stable).unwrap();
        assert!(files.fetched.borrow().is_empty(), "a version left whole was downloaded again");
        drop(held);
        assert!(store.delete("zomboid", Line::Released).unwrap().is_empty());
        assert!(!tmp.path().join("zomboid").exists());
    }

    #[test]
    fn a_second_open_waits_for_the_first_to_close() {
        let tmp = tempfile::tempdir().unwrap();
        let first = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let (waiting_tx, waiting) = std::sync::mpsc::channel();
        let (got_tx, got) = std::sync::mpsc::channel();
        let root = tmp.path().to_path_buf();
        let second = std::thread::spawn(move || {
            let store = Store::open(root, &mut || {
                waiting_tx.send(()).unwrap();
                Ok(())
            })
            .unwrap();
            got_tx.send(()).unwrap();
            drop(store);
        });
        waiting.recv_timeout(std::time::Duration::from_secs(60)).expect("the second open was not told it waited");
        assert!(got.try_recv().is_err(), "the second open got the store while the first held it");
        drop(first);
        got.recv_timeout(std::time::Duration::from_secs(60)).expect("the second open never got the store");
        second.join().unwrap();
    }

    #[test]
    fn an_open_that_will_not_wait_is_refused_while_another_has_the_store() {
        let tmp = tempfile::tempdir().unwrap();
        let first = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let e = Store::open(tmp.path().to_path_buf(), &mut || Err(Error::Invalid("in use".into()))).err().expect("opened a store another holds");
        assert_eq!(e.to_string(), Error::Invalid("in use".into()).to_string());
        drop(first);
        Store::open(tmp.path().to_path_buf(), &mut || Err(Error::Invalid("in use".into()))).unwrap();
    }

    #[test]
    fn a_version_folder_someone_changed_is_built_again() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"code-1", b"art");
        let got = install(&store, &files, &catalog).unwrap();
        std::fs::remove_file(got.dir.join("art/Art.jar")).unwrap();
        files.fetched.borrow_mut().clear();
        let again = install(&store, &files, &catalog).unwrap();
        assert_eq!(std::fs::read(again.dir.join("art/Art.jar")).unwrap(), b"art");
        assert!(files.fetched.borrow().is_empty(), "the blobs were there, so nothing was fetched");
        assert!(std::fs::read_dir(tmp.path().join("zomboid")).unwrap().all(|e| !e.unwrap().file_name().to_string_lossy().starts_with('.')));
    }

    #[test]
    fn a_version_folder_that_lost_its_manifest_is_built_again() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"code-1", b"art");
        let got = install(&store, &files, &catalog).unwrap();
        let manifest = std::fs::read(got.dir.join(MANIFEST_FILE)).unwrap();
        std::fs::remove_file(got.dir.join(MANIFEST_FILE)).unwrap();
        let again = install(&store, &files, &catalog).unwrap();
        assert_eq!(std::fs::read(again.dir.join(MANIFEST_FILE)).unwrap(), manifest);
        assert_eq!(std::fs::read(again.dir.join("art/Art.jar")).unwrap(), b"art");
    }

    #[test]
    fn two_files_with_one_hash_are_downloaded_and_counted_once() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let catalog = release(&mut files, "1.0.0", b"same", b"same");
        let mut seen = Vec::new();
        let entry = &catalog.packages[0];
        let got = store.install(&files, entry, entry.release(Channel::Stable).unwrap(), &mut |p| seen.push(p)).unwrap();
        assert_eq!(std::fs::read(got.dir.join("art/Art.jar")).unwrap(), b"same");
        let last = *seen.last().unwrap();
        assert_eq!((last.done, last.total), (last.total, (files.by_url[&format!("{BASE}/v1.0.0/cameraunlock-package.toml")].len() + 4) as u64));
    }

    #[test]
    fn a_current_version_another_catalog_signed_is_not_loaded() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap();
        let mut files = Files::default();
        let ours = release(&mut files, "1.0.0", b"code-1", b"art");
        install(&store, &files, &ours).unwrap();
        store.make_current("zomboid", "1.0.0", Line::Released).unwrap();
        let mut others = Files::default();
        let theirs = release(&mut others, "1.0.0", b"code-other", b"art");
        let e = store.current(&theirs.packages[0], Line::Released).unwrap_err().to_string();
        assert!(e.contains("not installed from this catalog"), "{e}");
        let e = install(&store, &others, &theirs).unwrap_err().to_string();
        assert!(e.contains("is not rebuilt as another"), "{e}");
        assert!(store.current(&ours.packages[0], Line::Released).unwrap().is_some());
    }

    #[test]
    fn ids_and_versions_from_outside_the_catalog_are_checked() {
        let tmp = tempfile::tempdir().unwrap();
        let store = Store::open(tmp.path().join("store"), &mut || Ok(())).unwrap();
        assert!(store.roll_back(r"..\..\x", Line::Released).is_err());
        assert!(store.make_current("zomboid", "../x", Line::Released).is_err());
        std::fs::create_dir_all(tmp.path().join("store").join("zomboid")).unwrap();
        std::fs::write(tmp.path().join("store").join("zomboid").join("previous"), "..\\..\\x\n").unwrap();
        assert!(store.roll_back("zomboid", Line::Released).unwrap_err().to_string().contains("version"));
    }

    #[test]
    fn a_version_not_in_the_store_cannot_be_made_current() {
        let tmp = tempfile::tempdir().unwrap();
        let e = Store::open(tmp.path().to_path_buf(), &mut || Ok(())).unwrap().make_current("zomboid", "9.9.9", Line::Released).unwrap_err().to_string();
        assert!(e.contains("not in the store"), "{e}");
    }
}
