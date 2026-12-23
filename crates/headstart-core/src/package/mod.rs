// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Packages: work released from a repo of its own, listed in the signed catalog, downloaded
//! into Headstart's store for a game the player starts and loaded into it by a backend. The
//! format is docs/packages.md's.

use std::collections::BTreeSet;
use std::path::{Component, Path, PathBuf};

use serde::Deserialize;

use crate::Error;

pub mod order;
pub mod settings;
pub mod sign;
pub mod store;

mod catalog_file;

pub use catalog_file::{kept_catalog, take_catalog, update_catalog};
pub use catalog_file::{split_signed, Taken, CATALOG_FILE, CATALOG_HOST, CATALOG_PATH};

/// A version's manifest, in the store and on a release.
pub const MANIFEST_FILE: &str = "cameraunlock-package.toml";
/// The store's folder of downloaded files, beside the packages' folders.
const BLOBS: &str = "blobs";

/// The `java-agent` interface this Headstart speaks.
const JAVA_AGENT_INTERFACE: u32 = 1;

/// The owner every package repo is under.
const OWNER: &str = "itsloopyo";

/// The repo Headstart's own releases are on. A constant here and not a field of the catalog, so
/// no catalog can name another product's installer.
const APP_REPO: &str = "itsloopyo/headstart";

/// The catalog's JSON, as the catalog repo writes it.
#[derive(Debug, Clone, PartialEq)]
pub struct Catalog {
    pub schema: u32,
    /// Rises with every catalog the catalog repo writes. Headstart takes none lower than the last it took.
    pub sequence: u64,
    pub packages: Vec<Entry>,
    /// Each entry this Headstart cannot read, set aside: one written for a later Headstart (a kind it
    /// does not know) leaves the others usable.
    pub set_aside: Vec<SetAside>,
    /// The release of Headstart itself the catalog names, when it names one.
    pub app: AppEntries,
    /// The pre-release of Headstart newer than it, from the catalog's `preview`, for a copy whose
    /// player has turned on testing updates.
    pub preview: AppEntries,
    /// The content release for this system, from the catalog's `content` or `content_linux`, or
    /// why it cannot be read.
    pub content: Option<Result<Content, String>>,
}

/// A content release: the profiles, and the engines they were tested with, of one version of
/// Headstart (docs/updates.md).
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Content {
    /// The only version of Headstart it is for.
    pub app: String,
    /// Rises with every content release for `app`.
    pub revision: u64,
    pub profiles: Download,
    /// None when the engines are the ones `app` was released with.
    pub engines: Option<Download>,
}

/// A release of Headstart as each kind of copy installs it.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct AppEntries {
    /// The Windows installer.
    pub exe: Option<AppEntry>,
    /// The Linux packages, from `app_linux`.
    pub deb: Option<AppEntry>,
    pub tar: Option<AppEntry>,
    /// None when `app_linux` has no `rpm`: releases before 0.0.6 have none.
    pub rpm: Option<AppEntry>,
}

impl AppEntries {
    fn read(app: Option<serde_json::Value>, linux: Option<serde_json::Value>) -> AppEntries {
        let exe = app.map(|value| AppEntry::from(AppRelease::read(value)));
        let deb = linux.clone().map(|value| AppEntry::from(AppRelease::read_linux(value, ".deb", |l| Ok(Some(l.deb)))));
        let tar = linux.clone().map(|value| AppEntry::from(AppRelease::read_linux(value, ".tar.gz", |l| Ok(Some(l.tar)))));
        // An app_linux with no rpm names no .rpm; one this Headstart cannot read is unreadable for the .rpm too.
        let rpm = linux.filter(|value| !value.is_object() || value.get("rpm").is_some()).map(|value| AppEntry::from(AppRelease::read_linux(value, ".rpm", |l| l.rpm.map(serde_json::from_value).transpose())));
        AppEntries { exe, deb, tar, rpm }
    }
}

/// What the catalog says of Headstart's own release.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum AppEntry {
    Named(AppRelease),
    /// An entry this Headstart cannot read, with why: one written for a later Headstart. It
    /// still says a release is out, which is all an installed copy needs to send the player
    /// for it.
    Unreadable(String),
}

/// A release of Headstart: its version and where its installer is, or the Linux package that
/// installs it.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct AppRelease {
    pub version: String,
    pub installer: Download,
}

/// The catalog's `app_linux`. Keys it does not know are passed over, so a later catalog can
/// name more packages (another architecture's) without leaving this Headstart behind.
#[derive(Deserialize)]
struct AppLinux {
    version: String,
    deb: Download,
    tar: Download,
    /// Read on its own, so a later catalog's `rpm` this Headstart cannot read leaves the .deb and
    /// the .tar.gz readable.
    #[serde(default)]
    rpm: Option<serde_json::Value>,
}

/// A catalog entry set aside, with the game it names when it names one.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize)]
pub struct SetAside {
    pub exe: Option<String>,
    pub why: String,
}

/// Keys this Headstart does not know are passed over, and `app`, `content` and their `_linux` twins are read apart from the rest: an
/// installed copy must be able to read the catalog that tells it a newer Headstart is out,
/// whatever that Headstart's catalog has gained.
#[derive(Deserialize)]
struct RawCatalog {
    schema: u32,
    sequence: u64,
    packages: Vec<serde_json::Value>,
    #[serde(default, deserialize_with = "present")]
    app: Option<serde_json::Value>,
    #[serde(default, deserialize_with = "present")]
    app_linux: Option<serde_json::Value>,
    #[serde(default, deserialize_with = "present")]
    preview: Option<serde_json::Value>,
    #[serde(default, deserialize_with = "present")]
    content: Option<serde_json::Value>,
    #[serde(default, deserialize_with = "present")]
    content_linux: Option<serde_json::Value>,
}

/// A key that is there, whatever it holds: a null `app` is an entry this Headstart cannot read,
/// where serde's own `Option` would read it as no entry.
fn present<'de, D: serde::Deserializer<'de>>(d: D) -> Result<Option<serde_json::Value>, D::Error> {
    serde_json::Value::deserialize(d).map(Some)
}

/// A package as the catalog lists it.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Entry {
    pub id: String,
    /// `itsloopyo/<name>`, the repo its releases are on.
    pub repo: String,
    pub name: String,
    pub game: Game,
    pub kind: Kind,
    pub channels: Channels,
}

/// The game a package is for.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Game {
    pub name: String,
    /// The executable's file name.
    pub exe: String,
    pub steam: Option<u32>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Kind {
    JavaAgent,
}

impl Kind {
    /// The backend that loads a package of this kind.
    pub fn backend(self) -> &'static str {
        match self {
            Kind::JavaAgent => "java",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Channels {
    pub stable: Option<Release>,
    pub dev: Option<Release>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Channel {
    Stable,
    Dev,
}

/// One release of a package: its version and where its manifest is.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Release {
    pub version: String,
    pub manifest: Download,
}

/// A file to download, with the hash and size it must have.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Download {
    pub url: String,
    pub sha256: String,
    pub size: u64,
}

/// A package's manifest, `cameraunlock-package.toml`.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Manifest {
    pub schema: u32,
    pub id: String,
    pub version: String,
    pub kind: Kind,
    pub interface: u32,
    #[serde(rename = "file")]
    pub files: Vec<File>,
    pub java_agent: Option<JavaAgent>,
}

/// A file of a package: where it goes in the package's folder and where it comes from.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct File {
    pub path: String,
    pub url: String,
    pub sha256: String,
    pub size: u64,
}

/// What a `java-agent` package loads.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct JavaAgent {
    /// The agent jar, one of the package's files.
    pub jar: String,
    /// System properties set before the agent starts; values may hold `{package}`, `{data}` and `{port}`.
    #[serde(default)]
    pub properties: std::collections::BTreeMap<String, String>,
}

fn invalid(what: String) -> Error {
    Error::Invalid(what)
}

/// Whether Windows keeps `name` for a device, with or without an extension, so no file or
/// folder can have it.
fn is_windows_device(name: &str) -> bool {
    let stem = name.split('.').next().unwrap_or("").to_ascii_uppercase();
    matches!(stem.as_str(), "CON" | "PRN" | "AUX" | "NUL")
        || ((stem.starts_with("COM") || stem.starts_with("LPT")) && stem.len() == 4 && stem.as_bytes()[3].is_ascii_digit() && stem.as_bytes()[3] != b'0')
}

pub fn check_id(id: &str, what: &str) -> Result<(), Error> {
    if id.is_empty() || !id.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-') {
        return Err(invalid(format!("{what} id \"{id}\" must be lowercase letters, digits and '-'")));
    }
    if id == BLOBS {
        return Err(invalid(format!("{what} id \"{id}\" is the name of the store's own blob folder")));
    }
    if is_windows_device(id) {
        return Err(invalid(format!("{what} id \"{id}\" is a name Windows cannot give a folder")));
    }
    Ok(())
}

/// A version names a folder beside `current` and `previous`, so it holds only what a folder
/// name can, and is neither of those.
pub fn check_version(version: &str, what: &str) -> Result<(), Error> {
    let ok = !version.is_empty()
        && version.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-' | b'+'))
        && version.bytes().next().is_some_and(|b| b.is_ascii_alphanumeric())
        && version.bytes().last().is_some_and(|b| b.is_ascii_alphanumeric());
    if !ok {
        return Err(invalid(format!("{what} version \"{version}\" must be letters, digits, '.', '-' and '+', starting and ending with a letter or digit")));
    }
    if ["current", "previous"].iter().any(|r| version.eq_ignore_ascii_case(r)) {
        return Err(invalid(format!("{what} version \"{version}\" is the name of one of the store's own files")));
    }
    if is_windows_device(version) {
        return Err(invalid(format!("{what} version \"{version}\" is a name Windows cannot give a folder")));
    }
    Ok(())
}

pub(crate) fn check_sha256(sha: &str, what: &str) -> Result<(), Error> {
    if sha.len() != 64 || !sha.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)) {
        return Err(invalid(format!("{what} sha256 \"{sha}\" is not 64 lowercase hex digits")));
    }
    Ok(())
}

/// Downloads come only from the package's own releases on GitHub.
pub(crate) fn check_url(url: &str, repo: &str, what: &str) -> Result<(), Error> {
    let prefix = format!("https://github.com/{repo}/releases/download/");
    let rest = url.strip_prefix(&prefix).unwrap_or("");
    if rest.is_empty() || rest.contains(['?', '#', '\\', '%']) || rest.chars().any(|c| c.is_whitespace() || c.is_control()) || rest.split('/').any(|p| p.is_empty() || p == "." || p == "..") {
        return Err(invalid(format!("{what} url \"{url}\" is not a release download under {prefix}")));
    }
    Ok(())
}

/// A path inside the package's folder: relative, with `/` between plain names.
pub(crate) fn check_path(path: &str, what: &str) -> Result<(), Error> {
    let plain = !path.is_empty()
        && !path.contains(['\\', ':'])
        && Path::new(path).components().all(|c| matches!(c, Component::Normal(_)))
        && path.split('/').all(|p| !p.is_empty() && !p.ends_with(['.', ' ']));
    if !plain {
        return Err(invalid(format!("{what} path \"{path}\" must be relative, with '/' between plain names")));
    }
    if path.chars().any(|c| c.is_control() || "<>\"|?*".contains(c)) || path.split('/').any(is_windows_device) {
        return Err(invalid(format!("{what} path \"{path}\" holds a name Windows cannot give a file")));
    }
    if path.eq_ignore_ascii_case(MANIFEST_FILE) {
        return Err(invalid(format!("{what} path \"{path}\" is where HeadStart keeps the package's manifest")));
    }
    Ok(())
}

impl Catalog {
    /// Reads and checks the catalog's JSON. An entry that does not check out is set aside with
    /// its reason, and so is a second entry with an id or a game already listed.
    pub fn parse(text: &str) -> Result<Catalog, Error> {
        let raw: RawCatalog = serde_json::from_str(text).map_err(|e| invalid(format!("the catalog does not parse: {e}")))?;
        if raw.schema != 1 {
            return Err(invalid(format!("the catalog is schema {}, and this HeadStart reads schema 1", raw.schema)));
        }
        let app = AppEntries::read(raw.app, raw.app_linux);
        let preview = raw.preview.map_or_else(AppEntries::default, |p| AppEntries::read(p.get("app").cloned(), p.get("app_linux").cloned()));
        let (key, content) = if cfg!(windows) { ("content", raw.content) } else { ("content_linux", raw.content_linux) };
        let content = content.map(|value| Content::read(value, &format!("the catalog's {key} entry")).map_err(|e| e.to_string()));
        let mut catalog = Catalog { schema: raw.schema, sequence: raw.sequence, packages: Vec::new(), set_aside: Vec::new(), app, preview, content };
        let mut ids = BTreeSet::new();
        let mut exes = BTreeSet::new();
        for (i, value) in raw.packages.into_iter().enumerate() {
            let named = value.get("id").and_then(|v| v.as_str()).map_or_else(|| format!("package {}", i + 1), |id| format!("package {id}"));
            let exe = value.get("game").and_then(|g| g.get("exe")).and_then(|v| v.as_str()).map(str::to_string);
            let entry = match serde_json::from_value::<Entry>(value).map_err(|e| invalid(format!("{named} does not parse: {e}"))).and_then(|e| e.check().map(|()| e)) {
                Ok(e) => e,
                Err(e) => {
                    catalog.set_aside.push(SetAside { exe, why: e.to_string() });
                    continue;
                }
            };
            if !ids.insert(entry.id.clone()) {
                catalog.set_aside.push(SetAside { exe, why: format!("the catalog lists package {} twice", entry.id) });
                continue;
            }
            if !exes.insert(entry.game.exe.to_ascii_lowercase()) {
                catalog.set_aside.push(SetAside { exe, why: format!("{named}: the catalog lists another package for {}", entry.game.exe) });
                continue;
            }
            catalog.packages.push(entry);
        }
        Ok(catalog)
    }

    /// The package for the game whose executable is `exe`; an error when the catalog lists one
    /// for it that this Headstart set aside, so the game is not loaded as if it had none.
    pub fn for_exe(&self, exe: &Path) -> Result<Option<&Entry>, Error> {
        let Some(name) = exe.file_name().and_then(|n| n.to_str()) else { return Ok(None) };
        if let Some(aside) = self.set_aside.iter().find(|a| a.exe.as_deref().is_some_and(|e| e.eq_ignore_ascii_case(name))) {
            return Err(invalid(format!("the catalog lists a package for {name} that this HeadStart cannot read: {}", aside.why)));
        }
        Ok(self.packages.iter().find(|e| e.game.exe.eq_ignore_ascii_case(name)))
    }

    pub fn get(&self, id: &str) -> Option<&Entry> {
        self.packages.iter().find(|e| e.id == id)
    }
}

/// The three numbers of a Headstart version, `X.Y.Z`, which order as the versions do.
pub fn app_version(version: &str) -> Option<[u64; 3]> {
    // One spelling per version: no sign, and no leading zero.
    let number = |p: &str| (p.bytes().all(|b| b.is_ascii_digit()) && (p == "0" || !p.starts_with('0'))).then(|| p.parse::<u64>().ok()).flatten();
    let mut parts = version.split('.').map(number);
    let numbers = [parts.next()??, parts.next()??, parts.next()??];
    parts.next().is_none().then_some(numbers)
}

/// Whether a package's `dev` version was built after its `stable` one. A nightly is named after
/// the release it was built on (`0.7.0-nightly.20261223.f28bd3d59`), so with the same numbers it
/// is the later one; any other suffix names a build that came before the release. A version that
/// does not start with `X.Y.Z` has no order, and is never the later one.
fn later_build(dev: &str, stable: &str) -> bool {
    let split = |v: &str| {
        let (numbers, suffix) = v.split_once('-').unwrap_or((v, ""));
        app_version(numbers).map(|n| (n, suffix.to_string()))
    };
    let (Some((dev, suffix)), Some((stable, _))) = (split(dev), split(stable)) else { return false };
    dev > stable || (dev == stable && suffix.starts_with("nightly."))
}

impl From<Result<AppRelease, Error>> for AppEntry {
    fn from(read: Result<AppRelease, Error>) -> AppEntry {
        match read {
            Ok(a) => AppEntry::Named(a),
            Err(e) => AppEntry::Unreadable(e.to_string()),
        }
    }
}

impl AppRelease {
    fn read(value: serde_json::Value) -> Result<AppRelease, Error> {
        let what = "the catalog's app entry";
        let app: AppRelease = serde_json::from_value(value).map_err(|e| invalid(format!("{what} does not parse: {e}")))?;
        app.checked(what, ".exe")
    }

    fn read_linux(value: serde_json::Value, extension: &str, package: fn(AppLinux) -> Result<Option<Download>, serde_json::Error>) -> Result<AppRelease, Error> {
        let what = "the catalog's app_linux entry";
        let linux: AppLinux = serde_json::from_value(value).map_err(|e| invalid(format!("{what} does not parse: {e}")))?;
        let version = linux.version.clone();
        let installer = package(linux).map_err(|e| invalid(format!("{what}'s *{extension} does not parse: {e}")))?.ok_or_else(|| invalid(format!("{what} names no *{extension}")))?;
        AppRelease { version, installer }.checked(what, extension)
    }

    /// Itself, when its version is one and its installer is a file named `*<extension>` on that
    /// version's own release.
    fn checked(self, what: &str, extension: &str) -> Result<AppRelease, Error> {
        let app = self;
        if app_version(&app.version).is_none() {
            return Err(invalid(format!("{what}: version \"{}\" is not X.Y.Z", app.version)));
        }
        let what = format!("{what} {} installer", app.version);
        let url = &app.installer.url;
        check_url(url, APP_REPO, &what)?;
        let under = format!("https://github.com/{APP_REPO}/releases/download/v{}/", app.version);
        let file = url.strip_prefix(&under).unwrap_or("");
        if file.contains('/') || !file.ends_with(extension) {
            return Err(invalid(format!("{what} url \"{url}\" is not a *{extension} under {under}")));
        }
        check_sha256(&app.installer.sha256, &what)?;
        if app.installer.size == 0 {
            return Err(invalid(format!("{what} has size 0")));
        }
        Ok(app)
    }
}

impl Content {
    fn read(value: serde_json::Value, what: &str) -> Result<Content, Error> {
        let content: Content = serde_json::from_value(value).map_err(|e| invalid(format!("{what} does not parse: {e}")))?;
        if app_version(&content.app).is_none() {
            return Err(invalid(format!("{what}: app \"{}\" is not X.Y.Z", content.app)));
        }
        content.check_pack(&content.profiles, &format!("{what}'s profiles"))?;
        if let Some(engines) = &content.engines {
            content.check_pack(engines, &format!("{what}'s engines"))?;
        }
        Ok(content)
    }

    /// Whether `pack` is a file on one of this version's content releases, up to this revision.
    fn check_pack(&self, pack: &Download, what: &str) -> Result<(), Error> {
        check_url(&pack.url, APP_REPO, what)?;
        let under = format!("https://github.com/{APP_REPO}/releases/download/content-{}-r", self.app);
        let on = pack.url.strip_prefix(&under).and_then(|rest| rest.split_once('/')).filter(|(_, file)| !file.contains('/'));
        let from = on.and_then(|(r, _)| r.parse::<u64>().ok().filter(|n| n.to_string() == r && (1..=self.revision).contains(n)));
        if from.is_none() {
            return Err(invalid(format!("{what} url \"{}\" is not a file on {under}1 to r{}", pack.url, self.revision)));
        }
        check_sha256(&pack.sha256, what)?;
        if pack.size == 0 {
            return Err(invalid(format!("{what} has size 0")));
        }
        Ok(())
    }
}

impl Entry {
    fn check(&self) -> Result<(), Error> {
        let what = format!("catalog package {}", self.id);
        check_id(&self.id, "catalog package")?;
        let name = self.repo.strip_prefix(&format!("{OWNER}/")).unwrap_or("");
        if name.is_empty() || !name.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.')) {
            return Err(invalid(format!("{what}: repo \"{}\" is not a repo under {OWNER}", self.repo)));
        }
        if self.name.trim().is_empty() || self.game.name.trim().is_empty() {
            return Err(invalid(format!("{what}: its name and its game's name must not be empty")));
        }
        let exe = &self.game.exe;
        if !exe.to_ascii_lowercase().ends_with(".exe") || exe.contains(['/', '\\', ':', '*', '?']) {
            return Err(invalid(format!("{what}: game exe \"{exe}\" is not an executable's file name")));
        }
        if self.channels.stable.is_none() && self.channels.dev.is_none() {
            return Err(invalid(format!("{what} has no release on either channel")));
        }
        for release in [&self.channels.stable, &self.channels.dev].into_iter().flatten() {
            check_version(&release.version, &what)?;
            check_url(&release.manifest.url, &self.repo, &format!("{what} {} manifest", release.version))?;
            check_sha256(&release.manifest.sha256, &format!("{what} {} manifest", release.version))?;
        }
        // A version is one build: its folder in the store is never rebuilt with other files.
        if let (Some(s), Some(d)) = (&self.channels.stable, &self.channels.dev) {
            if s.version == d.version && s.manifest != d.manifest {
                return Err(invalid(format!("{what}: stable and dev are both {} with different manifests", s.version)));
            }
        }
        Ok(())
    }

    /// The release on `channel`; a package with nothing on `dev` follows `stable` there.
    pub fn release(&self, channel: Channel) -> Option<&Release> {
        match channel {
            Channel::Stable => self.channels.stable.as_ref(),
            Channel::Dev => self.channels.dev.as_ref().or(self.channels.stable.as_ref()),
        }
    }

    /// The dev release, when it is a later build than the stable one or there is no stable one.
    /// A dev release stays listed after the stable release that follows it.
    pub fn prerelease(&self) -> Option<&Release> {
        self.channels.dev.as_ref().filter(|dev| self.channels.stable.as_ref().is_none_or(|stable| later_build(&dev.version, &stable.version)))
    }

    /// Whether `version` of the package is one its players have not been given as a release: it is
    /// later than the stable one, or named as a build between releases. A version out to be tried
    /// has a plain number, `0.7.1`, and stays a pre-release until the stable channel reaches it.
    pub fn is_prerelease(&self, version: &str) -> bool {
        version.contains('-') || self.channels.stable.as_ref().is_none_or(|stable| later_build(version, &stable.version))
    }
}

impl Manifest {
    /// Reads `cameraunlock-package.toml` and checks it is the release `entry` lists as `version`.
    pub fn parse(text: &str, entry: &Entry, version: &str) -> Result<Manifest, Error> {
        let m: Manifest = toml::from_str(text).map_err(|e| invalid(format!("{} {version}'s cameraunlock-package.toml does not parse: {e}", entry.id)))?;
        let what = format!("{} {version}'s cameraunlock-package.toml", entry.id);
        if m.schema != 1 {
            return Err(invalid(format!("{what} is schema {}, and this HeadStart reads schema 1", m.schema)));
        }
        if m.id != entry.id || m.version != version || m.kind != entry.kind {
            return Err(invalid(format!(
                "{what} names {} {} ({:?}), not the {:?} package the catalog lists",
                m.id, m.version, m.kind, entry.kind
            )));
        }
        let mut paths = BTreeSet::new();
        for f in &m.files {
            let fw = format!("{what}: file {}", f.path);
            check_path(&f.path, &fw)?;
            check_url(&f.url, &entry.repo, &fw)?;
            check_sha256(&f.sha256, &fw)?;
            if !paths.insert(f.path.to_lowercase()) {
                return Err(invalid(format!("{what} lists {} twice", f.path)));
            }
        }
        // The store builds a version as one folder, so no name in it can be both a file and a
        // folder of other files.
        for f in &m.files {
            for (i, _) in f.path.match_indices('/') {
                let folder = &f.path[..i];
                if paths.contains(&folder.to_lowercase()) || folder.eq_ignore_ascii_case(MANIFEST_FILE) {
                    return Err(invalid(format!("{what}: {folder} is both a file and a folder of other files ({})", f.path)));
                }
            }
        }
        match (m.kind, &m.java_agent) {
            (Kind::JavaAgent, None) => return Err(invalid(format!("{what} is a java-agent package with no [java_agent]"))),
            (Kind::JavaAgent, Some(agent)) => {
                if !m.files.iter().any(|f| f.path == agent.jar) {
                    return Err(invalid(format!("{what}: [java_agent] jar {} is not one of its files", agent.jar)));
                }
                for (key, value) in &agent.properties {
                    if key.is_empty() || key.contains(['=', '\r', '\n']) {
                        return Err(invalid(format!("{what}: property name \"{key}\" is not one a JVM takes")));
                    }
                    fill(value, Path::new("P"), Path::new("D"), 1).map_err(|e| invalid(format!("{what}: property {key}: {e}")))?;
                }
            }
        }
        Ok(m)
    }

    /// Why this Headstart cannot load the package, when it cannot.
    pub fn held_back(&self) -> Option<String> {
        let speaks = match self.kind {
            Kind::JavaAgent => JAVA_AGENT_INTERFACE,
        };
        (self.interface != speaks).then(|| {
            format!(
                "{} {} needs interface {} of its kind, and this HeadStart speaks {speaks}: update HeadStart to load it",
                self.id, self.version, self.interface
            )
        })
    }
}

/// `value` with `{package}`, `{data}` and `{port}` filled in. Any other `{` is refused, so a
/// manifest written for a later interface is not read as plain text.
pub fn fill(value: &str, package: &Path, data: &Path, port: u16) -> Result<String, String> {
    let mut out = String::new();
    let mut rest = value;
    while let Some(at) = rest.find(['{', '}']) {
        out.push_str(&rest[..at]);
        rest = &rest[at..];
        let (with, len) = if rest.starts_with("{package}") {
            (package.to_string_lossy().into_owned(), "{package}".len())
        } else if rest.starts_with("{data}") {
            (data.to_string_lossy().into_owned(), "{data}".len())
        } else if rest.starts_with("{port}") {
            (port.to_string(), "{port}".len())
        } else {
            return Err(format!(
                "\"{value}\" holds {}, and only {{package}}, {{data}} and {{port}} are filled in",
                &rest[..rest.find('}').map_or(rest.len(), |e| e + 1)]
            ));
        };
        out.push_str(&with);
        rest = &rest[len..];
    }
    out.push_str(rest);
    Ok(out)
}

/// Holds `path`, a lock file, until the file is dropped; Windows lets it go when the handle
/// closes, so a Headstart that dies frees it too. `waiting` is told when another holds it.
#[cfg(windows)]
pub(crate) fn lock(path: &Path, waiting: &mut dyn FnMut() -> Result<(), Error>) -> Result<std::fs::File, Error> {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Foundation::ERROR_LOCK_VIOLATION;
    use windows_sys::Win32::Storage::FileSystem::{LockFileEx, LOCKFILE_EXCLUSIVE_LOCK, LOCKFILE_FAIL_IMMEDIATELY};
    use windows_sys::Win32::System::IO::OVERLAPPED;
    let file = std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .open(path)
        .map_err(|e| Error::Io { what: format!("opening {}", path.display()), source: e })?;
    let take = |flags| {
        // SAFETY: the handle is the open file's, and the OVERLAPPED is zeroed and outlives the call.
        let ok = unsafe {
            let mut at: OVERLAPPED = std::mem::zeroed();
            LockFileEx(file.as_raw_handle(), flags, 0, u32::MAX, u32::MAX, &mut at)
        };
        if ok == 0 { Err(std::io::Error::last_os_error()) } else { Ok(()) }
    };
    match take(LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY) {
        Ok(()) => return Ok(file),
        Err(e) if e.raw_os_error() == Some(ERROR_LOCK_VIOLATION as i32) => waiting()?,
        Err(e) => return Err(Error::Io { what: format!("locking {}", path.display()), source: e }),
    }
    take(LOCKFILE_EXCLUSIVE_LOCK).map_err(|e| Error::Io { what: format!("locking {}", path.display()), source: e })?;
    Ok(file)
}

/// Holds `path`, a lock file, until the file is dropped; flock is let go when the file closes,
/// so a Headstart that dies frees it too. `waiting` is told when another holds it.
#[cfg(unix)]
pub(crate) fn lock(path: &Path, waiting: &mut dyn FnMut() -> Result<(), Error>) -> Result<std::fs::File, Error> {
    use std::os::fd::AsRawFd;
    let file = std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .open(path)
        .map_err(|e| Error::Io { what: format!("opening {}", path.display()), source: e })?;
    let take = |flags| {
        // SAFETY: the descriptor is the open file's.
        if unsafe { libc::flock(file.as_raw_fd(), flags) } == 0 { Ok(()) } else { Err(std::io::Error::last_os_error()) }
    };
    match take(libc::LOCK_EX | libc::LOCK_NB) {
        Ok(()) => return Ok(file),
        Err(e) if e.raw_os_error() == Some(libc::EWOULDBLOCK) => waiting()?,
        Err(e) => return Err(Error::Io { what: format!("locking {}", path.display()), source: e }),
    }
    take(libc::LOCK_EX).map_err(|e| Error::Io { what: format!("locking {}", path.display()), source: e })?;
    Ok(file)
}

/// Where a package's version lives in the store.
pub fn version_dir(root: &Path, id: &str, version: &str) -> PathBuf {
    root.join(id).join(version)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    pub(crate) const SHA: &str = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

    pub(crate) fn catalog_json(sequence: u64) -> String {
        format!(
            r#"{{"schema": 1, "sequence": {sequence}, "packages": [{{
                "id": "zomboid", "repo": "itsloopyo/zomboid", "name": "Zomboid Head Tracking",
                "game": {{"name": "Project Zomboid", "exe": "ProjectZomboid64.exe", "steam": 108600}},
                "kind": "java-agent",
                "channels": {{"stable": {{"version": "0.3.0", "manifest": {{
                    "url": "https://github.com/itsloopyo/zomboid/releases/download/v0.3.0/cameraunlock-package.toml",
                    "sha256": "{SHA}", "size": 10}}}}}}
            }}]}}"#
        )
    }

    pub(crate) fn manifest_toml(version: &str) -> String {
        format!(
            r#"schema = 1
id = "zomboid"
version = "{version}"
kind = "java-agent"
interface = 1

[[file]]
path = "Mod.jar"
url = "https://github.com/itsloopyo/zomboid/releases/download/v{version}/Mod-{version}.jar"
sha256 = "{SHA}"
size = 3

[java_agent]
jar = "Mod.jar"

[java_agent.properties]
"mod.home" = "{{data}}"
"mod.port" = "{{port}}"
"#
        )
    }

    fn entry() -> Entry {
        Catalog::parse(&catalog_json(1)).unwrap().packages.remove(0)
    }

    #[cfg(windows)]
    #[test]
    fn reads_a_catalog_and_finds_its_package_by_exe() {
        let c = Catalog::parse(&catalog_json(7)).unwrap();
        assert_eq!(c.sequence, 7);
        assert_eq!(c.for_exe(Path::new(r"C:\Games\PZ\projectzomboid64.EXE")).unwrap().unwrap().id, "zomboid");
        assert!(c.for_exe(Path::new("javaw.exe")).unwrap().is_none());
        let e = &c.packages[0];
        assert_eq!(e.release(Channel::Stable).unwrap().version, "0.3.0");
        assert_eq!(e.release(Channel::Dev).unwrap().version, "0.3.0", "dev follows stable when it has nothing of its own");
    }

    fn with_app(app: &str) -> String {
        catalog_json(1).replacen("\"packages\"", &format!("\"app\": {app}, \"packages\""), 1)
    }

    fn app_json(version: &str) -> String {
        format!(
            r#"{{"version": "{version}", "installer": {{
                "url": "https://github.com/itsloopyo/headstart/releases/download/v{version}/Headstart_{version}_x64-setup.exe",
                "sha256": "{SHA}", "size": 10}}}}"#
        )
    }

    const CONTENT: &str = if cfg!(windows) { "content" } else { "content_linux" };

    fn with_content(content: &str) -> Option<Result<Content, String>> {
        let text = catalog_json(1).replacen("\"packages\"", &format!("\"{CONTENT}\": {content}, \"packages\""), 1);
        let c = Catalog::parse(&text).unwrap();
        assert_eq!(c.packages.len(), 1, "the rest of the catalog is usable");
        c.content
    }

    fn content_json(app: &str, revision: &str, from: &str) -> String {
        format!(
            r#"{{"app": "{app}", "revision": {revision}, "profiles": {{
                "url": "https://github.com/itsloopyo/headstart/releases/download/{from}",
                "sha256": "{SHA}", "size": 10}}}}"#
        )
    }

    #[test]
    fn reads_the_content_release_the_catalog_names() {
        assert_eq!(with_content("null").unwrap().unwrap_err().is_empty(), false);
        assert_eq!(Catalog::parse(&catalog_json(1)).unwrap().content, None);
        let c = with_content(&content_json("0.0.6", "3", "content-0.0.6-r2/profiles.pack")).unwrap().unwrap();
        assert_eq!((c.app.as_str(), c.revision, c.engines), ("0.0.6", 3, None));
        for wrong in [
            content_json("0.0.6", "3", "content-0.0.6-r4/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.6-r0/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.6-r03/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.6-r+3/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.5-r3/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.6-r3/x/profiles.pack"),
            content_json("0.0.6", "3", "v0.0.6/profiles.pack"),
            content_json("0.6", "3", "content-0.6-r3/profiles.pack"),
            content_json("0.0.6", "-1", "content-0.0.6-r1/profiles.pack"),
            content_json("0.0.6", "3", "content-0.0.6-r3/profiles.pack").replace("\"size\": 10", "\"size\": 0"),
            content_json("0.0.6", "3", "content-0.0.6-r3/profiles.pack").replace("\"revision\"", "\"later\": 1, \"revision\""),
        ] {
            assert!(with_content(&wrong).unwrap().is_err(), "{wrong}");
        }
    }

    #[test]
    fn reads_the_release_of_headstart_the_catalog_names() {
        assert_eq!(Catalog::parse(&catalog_json(1)).unwrap().app, AppEntries::default());
        let c = Catalog::parse(&with_app(&app_json("0.1.1"))).unwrap();
        let Some(AppEntry::Named(app)) = &c.app.exe else { panic!("{:?}", c.app.exe) };
        assert_eq!((app.version.as_str(), app.installer.size), ("0.1.1", 10));
        assert_eq!(c.packages.len(), 1);
    }

    #[test]
    fn an_app_entry_it_cannot_read_still_says_a_release_is_out_and_leaves_the_packages_usable() {
        for (from, to) in [
            ("https://github.com/itsloopyo/headstart/", "https://github.com/itsloopyo/zomboid/"),
            ("https://github.com/itsloopyo/headstart/", "https://example.com/"),
            ("\"version\": \"0.1.1\"", "\"version\": \"0.1.1-dev.2\""),
            ("\"version\": \"0.1.1\"", "\"version\": \"0.1\""),
            ("\"version\": \"0.1.1\"", "\"version\": \"0.+1.1\""),
            ("\"version\": \"0.1.1\"", "\"version\": \"0.01.1\""),
            ("\"version\": \"0.1.1\"", "\"version\": \"9.9.9\""),
            ("/v0.1.1/", "/v0.1.0/"),
            ("/v0.1.1/", "/v0.1.1/x/"),
            ("/v0.1.1/", "/v0.1.1/%2e%2e/"),
            ("-setup.exe", "-setup.msi"),
            (SHA, "AAAA"),
            ("\"size\": 10", "\"size\": 0"),
            ("\"size\": 10", "\"size\": 10, \"delta\": {}"),
            (", \"installer\"", ", \"other\""),
        ] {
            let app = app_json("0.1.1");
            assert!(app.contains(from), "{from}");
            let c = Catalog::parse(&with_app(&app.replacen(from, to, 1))).unwrap();
            assert!(matches!(c.app.exe, Some(AppEntry::Unreadable(_))), "took {to}: {:?}", c.app.exe);
            assert_eq!(c.packages.len(), 1);
        }
        for other in ["null", "\"0.1.1\"", "[]"] {
            let c = Catalog::parse(&with_app(other)).unwrap();
            assert!(matches!(c.app.exe, Some(AppEntry::Unreadable(_))), "took {other}: {:?}", c.app.exe);
            assert_eq!(c.packages.len(), 1);
        }
    }

    fn linux_json(version: &str) -> String {
        let package = |name: &str, size: u32| format!(r#"{{"url": "https://github.com/itsloopyo/headstart/releases/download/v{version}/{name}", "sha256": "{SHA}", "size": {size}}}"#);
        format!(r#"{{"version": "{version}", "deb": {}, "tar": {}}}"#, package("Headstart_amd64.deb", 11), package("Headstart_amd64.tar.gz", 12))
    }

    fn with_linux(linux: &str) -> Catalog {
        Catalog::parse(&with_app(&app_json("0.1.1")).replacen("\"packages\"", &format!("\"app_linux\": {linux}, \"packages\""), 1)).unwrap()
    }

    #[test]
    fn reads_the_linux_packages_beside_the_windows_installer() {
        let sizes = |c: &Catalog| [&c.app.exe, &c.app.deb, &c.app.tar].map(|e| match e {
            Some(AppEntry::Named(a)) if a.version == "0.1.1" => a.installer.size,
            other => panic!("{other:?}"),
        });
        assert_eq!(sizes(&with_linux(&linux_json("0.1.1"))), [10, 11, 12]);
        let later = linux_json("0.1.1").replacen("\"deb\"", "\"deb_arm64\": {}, \"deb\"", 1);
        assert_eq!(sizes(&with_linux(&later)), [10, 11, 12], "a package for another machine hid this one's");
        assert_eq!(with_linux(&linux_json("0.1.1")).app.rpm, None, "a catalog from before the .rpm named one");
        let rpm = linux_json("0.1.1").replacen("\"deb\"", &format!(r#""rpm": {{"url": "https://github.com/itsloopyo/headstart/releases/download/v0.1.1/Headstart-0.1.1-1.x86_64.rpm", "sha256": "{SHA}", "size": 13}}, "deb""#), 1);
        let c = with_linux(&rpm);
        assert_eq!(sizes(&c), [10, 11, 12]);
        assert!(matches!(&c.app.rpm, Some(AppEntry::Named(a)) if a.installer.size == 13), "{:?}", c.app.rpm);
        let not_rpm = with_linux(&rpm.replace("x86_64.rpm", "x86_64.deb"));
        assert!(matches!((&not_rpm.app.deb, &not_rpm.app.rpm), (Some(AppEntry::Named(_)), Some(AppEntry::Unreadable(_)))), "{not_rpm:?}");
        for later in [rpm.replacen("\"size\": 13", "\"size\": 13, \"signed\": true", 1), rpm.replacen("\"size\": 13", "\"size\": \"13\"", 1)] {
            let c = with_linux(&later);
            assert_eq!(sizes(&c), [10, 11, 12], "an rpm it cannot read hid the .deb or the .tar.gz: {later}");
            assert!(matches!(&c.app.rpm, Some(AppEntry::Unreadable(_))), "{:?}", c.app.rpm);
        }
    }

    #[test]
    fn reads_a_preview_beside_the_release_and_one_it_cannot_read_leaves_that_usable() {
        let with = |preview: &str| Catalog::parse(&with_app(&app_json("0.1.1")).replacen("\"packages\"", &format!("\"preview\": {preview}, \"packages\""), 1)).unwrap();
        let c = with(&format!(r#"{{"app": {}, "app_linux": {}}}"#, app_json("0.1.2"), linux_json("0.1.2")));
        for (entry, size) in [(&c.preview.exe, 10), (&c.preview.deb, 11), (&c.preview.tar, 12)] {
            assert!(matches!(entry, Some(AppEntry::Named(a)) if a.version == "0.1.2" && a.installer.size == size), "{entry:?}");
        }
        assert!(matches!(&c.app.exe, Some(AppEntry::Named(a)) if a.version == "0.1.1"), "{:?}", c.app);
        for bad in ["null", "[]", "7"] {
            let c = with(bad);
            assert!(matches!(&c.app.exe, Some(AppEntry::Named(_))) && c.preview == AppEntries::default(), "{bad}: {c:?}");
        }
        let c = with(r#"{"app": {"version": "0.1.2"}}"#);
        assert!(matches!((&c.app.exe, &c.preview.exe, &c.preview.deb), (Some(AppEntry::Named(_)), Some(AppEntry::Unreadable(_)), None)), "{c:?}");
    }

    #[test]
    fn a_linux_entry_it_cannot_read_leaves_the_windows_one_and_the_packages_usable() {
        for bad in ["null".to_string(), "{}".into(), linux_json("0.1"), linux_json("0.1.1").replace("/v0.1.1/", "/v0.1.0/"), linux_json("0.1.1").replace("itsloopyo/headstart", "itsloopyo/other"), linux_json("0.1.1").replace(SHA, "AAAA")] {
            let c = with_linux(&bad);
            assert!(matches!((&c.app.exe, &c.app.deb, &c.app.tar), (Some(AppEntry::Named(_)), Some(AppEntry::Unreadable(_)), Some(AppEntry::Unreadable(_)))), "took {bad}: {c:?}");
            assert!(matches!(&c.app.rpm, None | Some(AppEntry::Unreadable(_))), "took {bad}: {c:?}");
            assert_eq!(c.packages.len(), 1);
        }
        let swapped = with_linux(&linux_json("0.1.1").replace("amd64.deb", "amd64.rpm"));
        assert!(matches!((&swapped.app.deb, &swapped.app.tar), (Some(AppEntry::Unreadable(_)), Some(AppEntry::Named(_)))), "{swapped:?}");
    }

    #[test]
    fn a_key_a_later_headstart_added_to_the_catalog_is_passed_over() {
        let c = Catalog::parse(&catalog_json(3).replacen("\"schema\"", "\"later\": [1], \"schema\"", 1)).unwrap();
        assert_eq!((c.sequence, c.packages.len(), c.set_aside.len(), c.app.exe), (3, 1, 0, None));
    }

    #[test]
    fn app_versions_order_by_their_numbers() {
        assert!(app_version("0.10.0").unwrap() > app_version("0.9.9").unwrap());
        assert_eq!(app_version("1.2.3"), Some([1, 2, 3]));
        for bad in ["1.2", "1.2.3.4", "1.2.x", "v1.2.3", "1.2.3-dev", "", "1..3", "+1.2.3", "01.2.3", "1.2.00", "18446744073709551616.0.0"] {
            assert_eq!(app_version(bad), None, "{bad}");
        }
    }

    #[test]
    fn refuses_a_catalog_that_points_off_the_package_s_releases() {
        for (from, to) in [
            ("https://github.com/itsloopyo/zomboid/releases/download/v0.3.0/", "https://example.com/"),
            ("https://github.com/itsloopyo/zomboid/releases/download/v0.3.0/", "https://github.com/someone/zomboid/releases/download/v0.3.0/"),
            ("v0.3.0/cameraunlock-package.toml", "v0.3.0/../../x"),
            ("v0.3.0/cameraunlock-package.toml", "v0.3.0/%2e%2e/x"),
            ("v0.3.0/cameraunlock-package.toml", "v0.3.0/a b"),
            ("\"itsloopyo/zomboid\"", "\"someone/zomboid\""),
            (SHA, "AAAA"),
            ("\"0.3.0\"", "\"../0.3.0\""),
            ("ProjectZomboid64.exe", "..\\\\x.exe"),
            ("\"kind\": \"java-agent\"", "\"kind\": \"dll\""),
            ("\"id\": \"zomboid\"", "\"id\": \"blobs\""),
            ("\"version\": \"0.3.0\"", "\"version\": \"Current\""),
            ("\"version\": \"0.3.0\"", "\"version\": \"previous\""),
            ("\"version\": \"0.3.0\"", "\"version\": \"0.3.\""),
        ] {
            let text = catalog_json(1).replacen(from, to, 1);
            assert_ne!(text, catalog_json(1), "{from}");
            let c = Catalog::parse(&text).unwrap();
            assert!(c.packages.is_empty() && c.set_aside.len() == 1, "took {to}: {c:?}");
        }
        assert!(Catalog::parse(&catalog_json(1).replacen("\"schema\": 1", "\"schema\": 2", 1)).is_err());
    }

    /// Written by the catalog repo's `pixi run fixture`, from pin.py itself.
    #[test]
    fn reads_what_the_catalog_repo_s_pin_writes() {
        let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/catalog");
        let c = Catalog::parse(&std::fs::read_to_string(dir.join("pinned.json")).unwrap()).unwrap();
        assert!(c.set_aside.is_empty(), "{:?}", c.set_aside);
        let e = &c.packages[0];
        assert_eq!((c.sequence, e.release(Channel::Dev).unwrap().version.as_str()), (5, "0.0.0-dev"));
        assert!(matches!(&c.app.exe, Some(AppEntry::Named(a)) if a.version == "0.1.1"), "{:?}", c.app.exe);
        assert!(matches!(&c.app.deb, Some(AppEntry::Named(a)) if a.version == "0.1.1"), "{:?}", c.app.deb);
        assert!(matches!(&c.app.tar, Some(AppEntry::Named(a)) if a.version == "0.1.1"), "{:?}", c.app.tar);
        assert!(matches!(&c.app.rpm, Some(AppEntry::Named(a)) if a.version == "0.1.1"), "{:?}", c.app.rpm);
        let m = Manifest::parse(&std::fs::read_to_string(dir.join("pinned-manifest.toml")).unwrap(), e, "1.0.0").unwrap();
        assert!(m.held_back().is_none());
        assert_eq!(m.java_agent.unwrap().properties["mod.home"], "{data}");
    }

    #[cfg(windows)]
    #[test]
    fn an_entry_for_a_later_headstart_leaves_the_others_usable() {
        let mut c: serde_json::Value = serde_json::from_str(&catalog_json(1)).unwrap();
        let mut later = c["packages"][0].clone();
        later["id"] = "later".into();
        later["kind"] = "native-dll".into();
        later["game"]["exe"] = "Later.exe".into();
        c["packages"].as_array_mut().unwrap().insert(0, later);
        let c = Catalog::parse(&c.to_string()).unwrap();
        assert_eq!(c.packages.iter().map(|e| e.id.as_str()).collect::<Vec<_>>(), ["zomboid"]);
        assert!(c.set_aside[0].why.contains("package later") && c.set_aside[0].why.contains("native-dll"), "{:?}", c.set_aside);
        let e = c.for_exe(Path::new(r"C:\g\later.exe")).unwrap_err().to_string();
        assert!(e.contains("cannot read"), "{e}");
    }

    #[test]
    fn a_dev_release_is_a_pre_release_only_while_it_is_the_later_build() {
        assert!(later_build("0.7.0-nightly.20261223.f28bd3d59", "0.7.0"), "a nightly is built on the release it is named after");
        assert!(later_build("0.7.1-nightly.20261223.f28bd3d59", "0.7.0"));
        assert!(later_build("0.10.0-dev.1", "0.9.0"), "by number, not by letter");
        assert!(!later_build("0.6.2-nightly.20261203.74e767179", "0.7.0"), "the release overtook it");
        assert!(!later_build("0.7.0-dev.5", "0.7.0"));
        assert!(!later_build("0.7.0", "0.7.0"));
        assert!(!later_build("nightly", "0.7.0"));

        let mut e = Catalog::parse(&catalog_json(1)).unwrap().packages.remove(0);
        assert_eq!(e.prerelease(), None, "no dev release");
        e.channels.dev = e.channels.stable.take();
        assert_eq!(e.prerelease(), e.channels.dev.as_ref(), "no stable release to be later than");
        assert!(e.is_prerelease("0.7.0"), "nothing is released");

        e.channels.stable = Some(Release { version: "0.7.0".into(), ..e.channels.dev.take().unwrap() });
        assert!(e.is_prerelease("0.7.1") && e.is_prerelease("0.7.0-nightly.20261223.f28bd3d59"));
        assert!(e.is_prerelease("0.6.2-nightly.20261203.74e767179"), "an old build between releases");
        assert!(!e.is_prerelease("0.7.0") && !e.is_prerelease("0.6.6"), "a release the player went back to");
    }

    #[test]
    fn one_version_on_both_channels_is_one_build() {
        let mut c: serde_json::Value = serde_json::from_str(&catalog_json(1)).unwrap();
        let mut dev = c["packages"][0]["channels"]["stable"].clone();
        c["packages"][0]["channels"]["dev"] = dev.clone();
        assert_eq!(Catalog::parse(&c.to_string()).unwrap().packages.len(), 1);
        dev["manifest"]["size"] = 11.into();
        c["packages"][0]["channels"]["dev"] = dev;
        let c = Catalog::parse(&c.to_string()).unwrap();
        assert!(c.packages.is_empty() && c.set_aside[0].why.contains("different manifests"), "{:?}", c.set_aside);
    }

    #[test]
    fn refuses_two_packages_for_one_game() {
        let mut c: serde_json::Value = serde_json::from_str(&catalog_json(1)).unwrap();
        let mut second = c["packages"][0].clone();
        second["id"] = "other".into();
        c["packages"].as_array_mut().unwrap().push(second);
        let c = Catalog::parse(&c.to_string()).unwrap();
        assert_eq!(c.packages.len(), 1);
        assert!(c.set_aside[0].why.contains("another package for ProjectZomboid64.exe"), "{:?}", c.set_aside);
    }

    #[test]
    fn reads_a_manifest_and_holds_it_to_the_catalog_s_entry() {
        let m = Manifest::parse(&manifest_toml("0.3.0"), &entry(), "0.3.0").unwrap();
        assert_eq!(m.java_agent.as_ref().unwrap().jar, "Mod.jar");
        assert!(m.held_back().is_none());
        let e = Manifest::parse(&manifest_toml("0.3.0"), &entry(), "0.3.1").unwrap_err().to_string();
        assert!(e.contains("not the"), "{e}");
    }

    #[test]
    fn refuses_a_manifest_with_a_bad_file() {
        for (from, to) in [
            ("path = \"Mod.jar\"", "path = \"../Mod.jar\""),
            ("path = \"Mod.jar\"", "path = \"C:/Mod.jar\""),
            ("path = \"Mod.jar\"", "path = \"a\\\\Mod.jar\""),
            ("jar = \"Mod.jar\"", "jar = \"Other.jar\""),
            ("\"{data}\"", "\"{home}\""),
            ("https://github.com/itsloopyo/zomboid/", "https://github.com/itsloopyo/other/"),
            ("interface = 1\n", "interface = 1\nextra = 2\n"),
        ] {
            let text = manifest_toml("0.3.0").replacen(from, to, 1);
            assert_ne!(text, manifest_toml("0.3.0"), "{from}");
            assert!(Manifest::parse(&text, &entry(), "0.3.0").is_err(), "took {to}");
        }
    }

    #[test]
    fn a_file_must_be_one_windows_can_make() {
        for bad in ["CON", "con.jar", "a/LPT1.txt", "Aux.Jar", "a?.jar", "a|b", "a<b", "tab	here"] {
            assert!(check_path(bad, "f").is_err(), "{bad}");
        }
        for good in ["CONFIG.jar", "COM0.jar", "lpt.jar", "console/a.jar"] {
            assert!(check_path(good, "f").is_ok(), "{good}");
        }
    }

    #[test]
    fn a_file_cannot_take_the_manifest_s_place() {
        assert!(check_path("art/cameraunlock-package.toml", "f").is_ok());
        let e = check_path("CameraUnlock-Package.TOML", "f").unwrap_err().to_string();
        assert!(e.contains("manifest"), "{e}");
    }

    #[test]
    fn an_id_or_version_must_be_a_folder_windows_can_make() {
        for bad in ["con", "nul", "aux", "prn", "com1", "lpt9"] {
            assert!(check_id(bad, "p").unwrap_err().to_string().contains("Windows"), "{bad}");
        }
        for bad in ["nul", "AUX", "Com1", "con.1", "lpt3.0-dev"] {
            assert!(check_version(bad, "p").unwrap_err().to_string().contains("Windows"), "{bad}");
        }
        for good in ["com0", "console", "nul-mod", "com10"] {
            assert!(check_id(good, "p").is_ok(), "{good}");
        }
        for good in ["1.0", "com0", "nul1.2", "auxiliary"] {
            assert!(check_version(good, "p").is_ok(), "{good}");
        }
    }

    #[test]
    fn a_name_cannot_be_both_a_file_and_a_folder() {
        let second = |path: &str| {
            manifest_toml("0.3.0").replacen(
                "[java_agent]",
                &format!("[[file]]\npath = \"{path}\"\nurl = \"https://github.com/itsloopyo/zomboid/releases/download/v0.3.0/b.jar\"\nsha256 = \"{SHA}\"\nsize = 3\n\n[java_agent]"),
                1,
            )
        };
        for (path, clash) in [("mod.jar/a.jar", "mod.jar"), ("Cameraunlock-Package.toml/a.jar", "Cameraunlock-Package.toml")] {
            let e = Manifest::parse(&second(path), &entry(), "0.3.0").unwrap_err().to_string();
            assert!(e.contains(&format!("{clash} is both a file and a folder")), "{e}");
        }
        let m = Manifest::parse(&second("lib/Mod.jar"), &entry(), "0.3.0").unwrap();
        assert_eq!(m.files.len(), 2);
    }

    #[test]
    fn holds_back_a_package_for_an_interface_it_does_not_speak() {
        let text = manifest_toml("0.3.0").replace("interface = 1", "interface = 2");
        let why = Manifest::parse(&text, &entry(), "0.3.0").unwrap().held_back().unwrap();
        assert!(why.contains("update HeadStart"), "{why}");
    }

    #[test]
    fn fills_the_package_and_data_folders() {
        let p = Path::new(r"C:\p");
        let d = Path::new(r"C:\d");
        assert_eq!(fill("{data}/x;{package}", p, d, 4300).unwrap(), r"C:\d/x;C:\p");
        assert_eq!(fill("{port}", p, d, 4300).unwrap(), "4300");
        assert_eq!(fill("plain", p, d, 4300).unwrap(), "plain");
        assert!(fill("{pkg}", p, d, 4300).is_err());
        assert!(fill("a}b", p, d, 4300).is_err());
    }
}
