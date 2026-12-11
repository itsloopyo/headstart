// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's own updates. The signed catalog names Headstart's newest
//! release; a newer one's installer is downloaded into the update folder, held to the hash the
//! catalog gives for it, and run by the app.
//!
//! On Linux the installer is a package: the .deb, the .rpm, or the .tar.gz a copy is unpacked from.
//!
//! The update folder holds at most one installer, `Headstart-<version>-setup.exe` (`-package` on
//! Linux), and `failed`,
//! which names a version whose install did not take. Nothing in the folder is trusted: the hash
//! an installer is held to always comes from the catalog. Nothing here locks the folder: the
//! app runs one of these at a time.

use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use crate::package::store::{fetch_checked, hex, io, remove_if_there, replace, Progress, Source};
use crate::package::{app_version, AppEntries, AppEntry, AppRelease, Catalog};
use crate::Error;

const FAILED: &str = "failed";
/// What a staged installer's file name ends with.
const INSTALLER: &str = if cfg!(windows) { "setup.exe" } else { "package" };

/// What a catalog says to a Headstart running version `running`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Offer {
    /// The catalog names no release, or none newer than the one running.
    None,
    Newer(AppRelease),
    /// The catalog names a release in a way this Headstart cannot read, with why.
    Unreadable(String),
}

/// What the catalog's `entry` for this kind of copy offers a Headstart running version
/// `running`. Only a higher version is an
/// offer: the installer itself would install a lower one.
pub fn offer(entry: Option<&AppEntry>, running: &str) -> Result<Offer, Error> {
    let here = app_version(running).ok_or_else(|| Error::Invalid(format!("this HeadStart's version, \"{running}\", is not X.Y.Z")))?;
    Ok(match entry {
        None => Offer::None,
        Some(AppEntry::Unreadable(why)) => Offer::Unreadable(why.clone()),
        // A named entry's version has been checked to be X.Y.Z.
        Some(AppEntry::Named(app)) if app_version(&app.version) > Some(here) => Offer::Newer(app.clone()),
        Some(AppEntry::Named(_)) => Offer::None,
    })
}

/// What the catalog offers a copy of Headstart running version `running`, whose `entry` picks its
/// own from a release: the newer of the release and, when `testing` updates, the pre-release.
pub fn offered<'a>(catalog: &'a Catalog, entry: impl Fn(&'a AppEntries) -> Option<&'a AppEntry>, testing: bool, running: &str) -> Result<Offer, Error> {
    let release = offer(entry(&catalog.app), running)?;
    if !testing {
        return Ok(release);
    }
    let preview = offer(entry(&catalog.preview), running)?;
    Ok(match (&release, &preview) {
        (_, Offer::None) | (Offer::Newer(_), Offer::Unreadable(_)) => release,
        (Offer::Newer(r), Offer::Newer(p)) if app_version(&r.version) >= app_version(&p.version) => release,
        _ => preview,
    })
}

/// Where the installer of `version` is kept in the update folder `dir`.
pub fn installer_path(dir: &Path, version: &str) -> PathBuf {
    dir.join(format!("Headstart-{version}-{INSTALLER}"))
}

/// Holds the file at `path` to the size and hash the catalog gives for `app`'s installer.
pub fn verify(path: &Path, app: &AppRelease) -> Result<(), Error> {
    let mut file = std::fs::File::open(path).map_err(io(format!("opening {}", path.display())))?;
    let mut hasher = Sha256::new();
    let got = std::io::copy(&mut file, &mut hasher).map_err(io(format!("reading {}", path.display())))?;
    let sha = hex(&hasher.finalize());
    if got != app.installer.size || sha != app.installer.sha256 {
        return Err(Error::Invalid(format!(
            "{} is {got} bytes with sha256 {sha}, and the catalog says HeadStart {}'s installer is {} bytes with sha256 {}",
            path.display(),
            app.version,
            app.installer.size,
            app.installer.sha256
        )));
    }
    Ok(())
}

/// The installer of `app` in the update folder `dir`, downloaded if the one there is not it.
/// The bytes go to a `.part` file and are renamed in only once their hash matches. Whatever
/// else the folder held (an older installer, the mark of another version's failed install) is
/// deleted first.
pub fn stage(source: &dyn Source, dir: &Path, app: &AppRelease, progress: &mut dyn FnMut(Progress)) -> Result<PathBuf, Error> {
    std::fs::create_dir_all(dir).map_err(io(format!("making {}", dir.display())))?;
    let installer = installer_path(dir, &app.version);
    let keeps_mark = failed(dir)?.is_some_and(|f| f.version == app.version);
    for entry in std::fs::read_dir(dir).map_err(io(format!("listing {}", dir.display())))? {
        let path = entry.map_err(io(format!("listing {}", dir.display())))?.path();
        if path != installer && !(keeps_mark && path == dir.join(FAILED)) {
            remove_if_there(&path)?;
        }
    }
    if installer.is_file() {
        match verify(&installer, app) {
            Ok(()) => return Ok(installer),
            // Not the installer the catalog names, so it is downloaded again. One that cannot
            // be read is an error of its own.
            Err(Error::Invalid(_)) => remove_if_there(&installer)?,
            Err(e) => return Err(e),
        }
    }
    let part = dir.join(format!("Headstart-{}-{INSTALLER}.part", app.version));
    let total = app.installer.size;
    let mut done = 0u64;
    fetch_checked(source, &app.installer.url, &part, &installer, &app.installer.sha256, total, &mut |n| {
        done += n;
        progress(Progress { done, total });
    })?;
    Ok(installer)
}

/// Empties the update folder `dir`, for when the catalog offers nothing newer than the
/// Headstart running: what is there is left from a version this one has caught up with.
pub fn discard(dir: &Path) -> Result<(), Error> {
    remove_if_there(dir)
}

/// An install that did not take.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Failed {
    pub version: String,
    pub why: String,
}

/// Records in the update folder `dir` that the install of `version` did not take, so it is not
/// run again at each start.
pub fn mark_failed(dir: &Path, version: &str, why: &str) -> Result<(), Error> {
    let why = why.replace(['\r', '\n'], " ");
    replace(&dir.join(FAILED), &format!("{version}\n{why}\n"))
}

/// The install the update folder `dir` records as failed, if it records one.
pub fn failed(dir: &Path) -> Result<Option<Failed>, Error> {
    let path = dir.join(FAILED);
    let text = match std::fs::read_to_string(&path) {
        Ok(text) => text,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(Error::Io { what: format!("reading {}", path.display()), source: e }),
    };
    let (version, why) = text.split_once('\n').ok_or_else(|| Error::Invalid(format!("{} does not hold a version and a reason", path.display())))?;
    Ok(Some(Failed { version: version.to_string(), why: why.trim_end().to_string() }))
}

/// Forgets a failed install, for the player's Try again.
pub fn clear_failed(dir: &Path) -> Result<(), Error> {
    remove_if_there(&dir.join(FAILED))
}

/// For the start of a Headstart running version `running`, once the caller has seen that its
/// install finished: whether the update folder `dir` holds that version's installer, which is
/// how the first start after an update knows it is one. It answers yes once: the installer is
/// renamed away and any mark deleted.
pub fn finish(dir: &Path, running: &str) -> Result<bool, Error> {
    let done = dir.join(format!("Headstart-{running}-{INSTALLER}.done"));
    remove_if_there(&done)?;
    let installer = installer_path(dir, running);
    if !installer.is_file() {
        return Ok(false);
    }
    std::fs::rename(&installer, &done).map_err(io(format!("renaming {} to {}", installer.display(), done.display())))?;
    clear_failed(dir)?;
    // The installer that started this Headstart may still be running, and Windows deletes no
    // running program. It can be renamed, and the next start deletes it.
    let _ = std::fs::remove_file(&done);
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::package::Download;
    use std::cell::RefCell;

    struct Files {
        body: Vec<u8>,
        fetched: RefCell<u32>,
    }

    impl Source for Files {
        fn fetch(&self, url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
            *self.fetched.borrow_mut() += 1;
            if self.body.len() as u64 > limit {
                return Err(format!("{url} sent more than {limit} bytes"));
            }
            self.body.chunks(3).try_for_each(sink)
        }
    }

    fn release(version: &str, body: &[u8]) -> AppRelease {
        AppRelease {
            version: version.into(),
            installer: Download {
                url: format!("https://github.com/itsloopyo/headstart/releases/download/v{version}/Headstart_{version}_x64-setup.exe"),
                sha256: hex(&Sha256::digest(body)),
                size: body.len() as u64,
            },
        }
    }

    #[test]
    fn only_a_higher_version_is_an_offer() {
        let named = |v: &str| AppEntry::Named(release(v, b"x"));
        assert_eq!(offer(None, "0.1.0").unwrap(), Offer::None);
        assert_eq!(offer(Some(&named("0.1.0")), "0.1.0").unwrap(), Offer::None);
        assert_eq!(offer(Some(&named("0.1.0")), "0.2.0").unwrap(), Offer::None);
        assert_eq!(offer(Some(&named("0.10.0")), "0.9.0").unwrap(), Offer::Newer(release("0.10.0", b"x")));
        assert_eq!(offer(Some(&AppEntry::Unreadable("why".into())), "0.1.0").unwrap(), Offer::Unreadable("why".into()));
        assert!(offer(Some(&named("0.2.0")), "0.1.0-dev").is_err());
    }

    #[test]
    fn a_pre_release_is_offered_only_to_a_copy_testing_updates_and_only_when_it_is_the_newer() {
        let offers = |app: &str, preview: Option<&str>, testing: bool| {
            let mut catalog = Catalog::parse(r#"{"schema": 1, "sequence": 1, "packages": []}"#).unwrap();
            catalog.app.exe = Some(AppEntry::Named(release(app, b"x")));
            catalog.preview.exe = preview.map(|v| AppEntry::Named(release(v, b"x")));
            match offered(&catalog, |named| named.exe.as_ref(), testing, "0.1.1").unwrap() {
                Offer::Newer(app) => Some(app.version),
                _ => None,
            }
        };
        assert_eq!(offers("0.1.1", Some("0.1.2"), false), None);
        assert_eq!(offers("0.1.1", Some("0.1.2"), true).as_deref(), Some("0.1.2"));
        assert_eq!(offers("0.1.0", Some("0.1.2"), true).as_deref(), Some("0.1.2"));
        assert_eq!(offers("0.1.3", Some("0.1.2"), true).as_deref(), Some("0.1.3"));
        assert_eq!(offers("0.1.2", None, true).as_deref(), Some("0.1.2"));
        assert_eq!(offers("0.1.1", Some("0.1.1"), true), None);
    }

    #[test]
    fn stages_the_installer_once_and_clears_what_was_there_before() {
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path().join("游戏 игра ゲーム 게임 เกม ığİ");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(installer_path(&dir, "0.1.0"), b"old").unwrap();
        std::fs::write(dir.join(format!("Headstart-0.1.1-{INSTALLER}.part")), b"inst").unwrap();
        std::fs::create_dir(dir.join("left")).unwrap();
        mark_failed(&dir, "0.1.0", "exit code 2").unwrap();
        let files = Files { body: b"installer".to_vec(), fetched: RefCell::new(0) };
        let app = release("0.1.1", b"installer");
        let mut seen = Vec::new();
        let path = stage(&files, &dir, &app, &mut |p| seen.push(p)).unwrap();
        assert_eq!(path, installer_path(&dir, "0.1.1"));
        assert_eq!(std::fs::read(&path).unwrap(), b"installer");
        assert_eq!(seen.last(), Some(&Progress { done: 9, total: 9 }));
        let left: Vec<_> = std::fs::read_dir(&dir).unwrap().map(|e| e.unwrap().path()).collect();
        assert_eq!(left, std::slice::from_ref(&path));

        mark_failed(&dir, "0.1.1", "exit code 2").unwrap();
        assert_eq!(stage(&files, &dir, &app, &mut |_| {}).unwrap(), path);
        assert_eq!(*files.fetched.borrow(), 1, "an installer already there and checked was downloaded again");
        assert_eq!(failed(&dir).unwrap(), Some(Failed { version: "0.1.1".into(), why: "exit code 2".into() }), "staging the same version forgot its failed install");
    }

    #[test]
    fn an_installer_that_is_not_the_one_the_catalog_names_is_not_kept() {
        let tmp = tempfile::tempdir().unwrap();
        let app = release("0.1.1", b"installer");
        for body in [&b"imposter!"[..], b"short", b"far too long for it"] {
            let files = Files { body: body.to_vec(), fetched: RefCell::new(0) };
            assert!(stage(&files, tmp.path(), &app, &mut |_| {}).is_err(), "{body:?}");
            assert_eq!(std::fs::read_dir(tmp.path()).unwrap().count(), 0, "{body:?}");
        }
        std::fs::write(installer_path(tmp.path(), "0.1.1"), b"tampered!").unwrap();
        assert!(verify(&installer_path(tmp.path(), "0.1.1"), &app).is_err());
        let files = Files { body: b"installer".to_vec(), fetched: RefCell::new(0) };
        let path = stage(&files, tmp.path(), &app, &mut |_| {}).unwrap();
        assert_eq!((std::fs::read(&path).unwrap().as_slice(), *files.fetched.borrow()), (&b"installer"[..], 1));
        verify(&path, &app).unwrap();
    }

    #[test]
    fn the_first_start_after_an_update_finds_its_own_installer_and_deletes_it() {
        let tmp = tempfile::tempdir().unwrap();
        assert!(!finish(tmp.path(), "0.1.1").unwrap());
        std::fs::write(installer_path(tmp.path(), "0.1.1"), b"installer").unwrap();
        mark_failed(tmp.path(), "0.1.1", "exit code 2").unwrap();
        assert!(!finish(tmp.path(), "0.1.0").unwrap(), "the old version took a newer installer for its own");
        assert!(finish(tmp.path(), "0.1.1").unwrap());
        assert_eq!(std::fs::read_dir(tmp.path()).unwrap().count(), 0);
        assert!(!finish(tmp.path(), "0.1.1").unwrap());
    }

    #[test]
    fn nothing_newer_on_offer_empties_the_folder() {
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path().join("update");
        discard(&dir).unwrap();
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(installer_path(&dir, "0.1.1"), b"installer").unwrap();
        mark_failed(&dir, "0.1.1", "exit code 2").unwrap();
        discard(&dir).unwrap();
        assert!(!dir.exists());
    }

    #[test]
    fn a_failed_install_is_remembered_until_cleared() {
        let tmp = tempfile::tempdir().unwrap();
        assert_eq!(failed(tmp.path()).unwrap(), None);
        mark_failed(tmp.path(), "0.1.1", "the installer exited with code 2:\r\nbackend in use").unwrap();
        assert_eq!(failed(tmp.path()).unwrap(), Some(Failed { version: "0.1.1".into(), why: "the installer exited with code 2:  backend in use".into() }));
        clear_failed(tmp.path()).unwrap();
        assert_eq!(failed(tmp.path()).unwrap(), None);
        std::fs::write(tmp.path().join(FAILED), b"junk").unwrap();
        assert!(failed(tmp.path()).is_err());
    }
}
