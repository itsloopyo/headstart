// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! How Headstart's update goes in on Linux. A copy unpacked from the .tar.gz changes places with
//! the new one, unpacked beside it. The .deb is installed by `headstart-cli install-update`, which
//! the app runs as root through pkexec.

use std::collections::BTreeSet;
use std::ffi::CString;
use std::io::Read;
use std::os::unix::ffi::OsStrExt;
use std::os::fd::AsRawFd;
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::process::Command;

use crate::package::store::{io, remove_if_there};
use crate::package::{kept_catalog, sign};
use crate::update::{offer, verify, Offer};
use crate::Error;

/// Where root puts the .deb to check and install it. Only root can write to /var/cache, so what
/// was checked there is what apt installs.
const ROOT_STAGE: &str = "/var/cache/headstart-update";
/// Held through a root install, so a second one cannot change the .deb the first has checked.
const ROOT_LOCK: &str = "/run/headstart-update.lock";
/// The .tar.gz's list of every file and folder in it, one a line, from its `Headstart` folder.
/// scripts/linux-tarball.sh writes it.
const FILES: &str = "lib/Headstart/files.txt";

fn invalid(what: String) -> Error {
    Error::Invalid(what)
}

/// Whether everything under `dir`, a folder in `root`, is in `listed`. Links are not followed.
fn all_listed(root: &Path, dir: &Path, listed: &BTreeSet<&str>) -> std::io::Result<bool> {
    for entry in std::fs::read_dir(dir)? {
        let entry = entry?;
        let path = entry.path();
        if !path.strip_prefix(root).ok().and_then(Path::to_str).is_some_and(|p| listed.contains(p)) {
            return Ok(false);
        }
        if entry.file_type()?.is_dir() && !all_listed(root, &path, listed)? {
            return Ok(false);
        }
    }
    Ok(true)
}

/// Whether `root` holds only what the .tar.gz put there, by the list that came in it.
fn only_ours(root: &Path) -> bool {
    let Ok(files) = std::fs::read_to_string(root.join(FILES)) else { return false };
    all_listed(root, root, &files.lines().collect()).unwrap_or(false)
}

fn writable(dir: &Path) -> bool {
    CString::new(dir.as_os_str().as_bytes()).is_ok_and(|d| unsafe { libc::access(d.as_ptr(), libc::W_OK) } == 0)
}

/// The folder of the copy `exe` runs from, when it is the .tar.gz's `Headstart` folder and this
/// user can replace it. The whole folder is replaced, so one that holds anything else (the
/// archive unpacked into ~/.local, or a file of the player's) is not one.
pub fn unpacked_root(exe: &Path) -> Option<PathBuf> {
    let root = exe.parent()?.parent()?;
    (exe == root.join("bin/headstart") && only_ours(root) && writable(root) && writable(root.parent()?)).then(|| root.to_path_buf())
}

/// Where the new copy is unpacked, on the same disk as `root`; after `exchange`, the old copy.
pub fn beside(root: &Path) -> Result<PathBuf, Error> {
    let name = root.file_name().ok_or_else(|| invalid(format!("{} has no name", root.display())))?;
    Ok(root.with_file_name(format!(".{}.headstart-update", name.to_string_lossy())))
}

/// Deletes what an update left beside `root`: the old copy, or a new one not fully unpacked,
/// which may not have its list yet. An old copy something was added to is left there.
pub fn clear_beside(root: &Path) -> Result<(), Error> {
    let left = beside(root)?;
    if left.join(FILES).exists() && !only_ours(&left) {
        return Err(invalid(format!("{} is the Headstart from before the last update, and holds files that are not Headstart's: move them, then delete it", left.display())));
    }
    remove_if_there(&left)
}

fn run(command: &mut Command, what: &str) -> Result<String, Error> {
    let out = command.output().map_err(io(what.to_string()))?;
    if !out.status.success() {
        return Err(invalid(format!("{what} stopped ({}): {}", out.status, String::from_utf8_lossy(&out.stderr).trim())));
    }
    Ok(String::from_utf8_lossy(&out.stdout).trim().to_string())
}

/// Unpacks `archive`, already checked against the catalog, beside `root`, and has the Headstart
/// in it say its version: one that needs a library this system does not have never replaces
/// one that works.
pub fn unpack(archive: &Path, root: &Path, version: &str) -> Result<(), Error> {
    let new = beside(root)?;
    clear_beside(root)?;
    std::fs::create_dir(&new).map_err(io(format!("making {}", new.display())))?;
    let unpacked = (|| {
        run(Command::new("tar").args(["--no-same-owner", "--strip-components=1", "-xzf"]).arg(archive).arg("-C").arg(&new), "unpacking the update with tar")?;
        let said = run(Command::new(new.join("bin/headstart")).arg("--version"), &format!("trying Headstart {version} on this system"))?;
        if said != version {
            return Err(invalid(format!("the package of Headstart {version} holds a Headstart that says it is \"{said}\"")));
        }
        if unpacked_root(&new.join("bin/headstart")).is_none() {
            return Err(invalid(format!("the package of Headstart {version} is not laid out as this Headstart expects")));
        }
        // On the disk before it takes the old copy's place, or a power cut could leave neither.
        let dir = std::fs::File::open(&new).map_err(io(format!("opening {}", new.display())))?;
        if unsafe { libc::syncfs(dir.as_raw_fd()) } != 0 {
            return Err(Error::Io { what: format!("writing {} to the disk", new.display()), source: std::io::Error::last_os_error() });
        }
        Ok(())
    })();
    if unpacked.is_err() {
        // Why it failed is what is reported; the next update clears what this leaves.
        let _ = remove_if_there(&new);
    }
    unpacked
}

/// Has `root` and the copy beside it change places in one step, so there is a whole Headstart at
/// `root` whenever this stops. Done twice, it is undone.
pub fn exchange(root: &Path) -> Result<(), Error> {
    let new = beside(root)?;
    // Looked at again: the last look was when Headstart started.
    if !only_ours(root) {
        return Err(invalid(format!("{} holds files that are not Headstart's, and the update replaces the whole folder: move them out of it", root.display())));
    }
    let c = |p: &Path| CString::new(p.as_os_str().as_bytes()).map_err(|_| invalid(format!("{} holds a NUL", p.display())));
    let (from, to) = (c(&new)?, c(root)?);
    if unsafe { libc::renameat2(libc::AT_FDCWD, from.as_ptr(), libc::AT_FDCWD, to.as_ptr(), libc::RENAME_EXCHANGE) } != 0 {
        return Err(Error::Io { what: format!("putting the new Headstart at {}", root.display()), source: std::io::Error::last_os_error() });
    }
    Ok(())
}

/// Installs `deb` with apt, as root, when it is the .deb of a Headstart newer than `running` that
/// the signed catalog kept in `catalog` names. The caller is whoever gave an administrator's
/// password, so nothing it passes is trusted: the catalog's signature is checked here, and the
/// .deb is checked once it is where only root can change it.
pub fn install_deb(catalog: &Path, deb: &Path, running: &str) -> Result<String, Error> {
    // pkexec passes on its caller's, which could leave the .deb open to anyone's changes.
    unsafe { libc::umask(0o022) };
    let lock = std::fs::OpenOptions::new().write(true).create(true).truncate(false).mode(0o600).open(ROOT_LOCK).map_err(io(format!("opening {ROOT_LOCK}")))?;
    if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
        return Err(Error::Io { what: "another Headstart update is being installed".into(), source: std::io::Error::last_os_error() });
    }
    let stage = Path::new(ROOT_STAGE);
    remove_if_there(stage)?;
    // Open to reading, for the user apt reads packages as.
    std::fs::DirBuilder::new().mode(0o755).create(stage).map_err(io(format!("making {ROOT_STAGE}")))?;
    let installed = checked_copy(catalog, sign::CATALOG_KEY, deb, running, stage).and_then(|(copy, version)| {
        run(
            Command::new("/usr/bin/apt-get")
                .env("DEBIAN_FRONTEND", "noninteractive")
                .args(["-y", "--no-remove", "-o", "DPkg::Lock::Timeout=120", "install"])
                .arg(&copy),
            "apt-get",
        )?;
        Ok(version)
    });
    let cleared = remove_if_there(stage);
    let version = installed?;
    cleared?;
    Ok(version)
}

/// `deb` copied into `stage` and held to the catalog, with the version it installs.
fn checked_copy(catalog: &Path, key: &str, deb: &Path, running: &str, stage: &Path) -> Result<(PathBuf, String), Error> {
    let (catalog, _) = kept_catalog(catalog, key)?.ok_or_else(|| invalid(format!("there is no catalog in {}", catalog.display())))?;
    let app = match offer(catalog.app_deb.as_ref(), running)? {
        Offer::Newer(app) => app,
        Offer::None => return Err(invalid(format!("the catalog names no .deb newer than Headstart {running}"))),
        Offer::Unreadable(why) => return Err(invalid(why)),
    };
    let copy = stage.join("headstart.deb");
    let file = std::fs::File::open(deb).map_err(io(format!("opening {}", deb.display())))?;
    let mut out = std::fs::File::create(&copy).map_err(io(format!("making {}", copy.display())))?;
    std::io::copy(&mut file.take(app.installer.size + 1), &mut out).map_err(io(format!("copying {} to {}", deb.display(), copy.display())))?;
    drop(out);
    verify(&copy, &app)?;
    Ok((copy, app.version))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::PermissionsExt;

    /// A copy laid out as the .tar.gz has it, whose Headstart runs `script`.
    fn copy_at(root: &Path, script: &str) {
        std::fs::create_dir_all(root.join("bin")).unwrap();
        std::fs::create_dir_all(root.join("lib/Headstart/backend")).unwrap();
        std::fs::create_dir_all(root.join("share")).unwrap();
        let exe = root.join("bin/headstart");
        std::fs::write(&exe, format!("#!/bin/sh\n{script}\n")).unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        std::fs::write(root.join(FILES), "bin\nbin/headstart\nlib\nlib/Headstart\nlib/Headstart/backend\nlib/Headstart/files.txt\nshare\n").unwrap();
    }

    fn archive(tmp: &Path, script: &str) -> PathBuf {
        copy_at(&tmp.join("build/Headstart"), script);
        let archive = tmp.join("update");
        assert!(Command::new("tar").arg("-czf").arg(&archive).arg("-C").arg(tmp.join("build")).arg("Headstart").status().unwrap().success());
        archive
    }

    #[test]
    fn only_a_folder_that_is_all_headstart_s_is_replaced() {
        let tmp = tempfile::tempdir().unwrap();
        let root = tmp.path().join("My Headstart");
        copy_at(&root, "");
        let exe = root.join("bin/headstart");
        assert_eq!(unpacked_root(&exe), Some(root.clone()));
        for other in ["notes.txt", "bin/other", "lib/python3", "share/Steam", "lib/Headstart/backend/mine.toml"] {
            std::fs::write(root.join(other), "mine").unwrap();
            assert_eq!(unpacked_root(&exe), None, "took a folder with {other} in it");
            assert!(exchange(&root).unwrap_err().to_string().contains("not Headstart's"));
            std::fs::remove_file(root.join(other)).unwrap();
        }
        std::fs::remove_file(root.join(FILES)).unwrap();
        assert_eq!(unpacked_root(&exe), None);
        assert_eq!(unpacked_root(Path::new("/usr/bin/headstart")), None);
    }

    #[test]
    fn the_new_copy_takes_the_old_one_s_place_and_back() {
        let tmp = tempfile::tempdir().unwrap();
        let root = tmp.path().join("Headstart");
        copy_at(&root, "echo 0.1.0");
        let says = || run(&mut Command::new(root.join("bin/headstart")), "x").unwrap();
        unpack(&archive(tmp.path(), "echo 0.2.0"), &root, "0.2.0").unwrap();
        assert_eq!(says(), "0.1.0");
        exchange(&root).unwrap();
        assert_eq!(says(), "0.2.0");
        exchange(&root).unwrap();
        assert_eq!(says(), "0.1.0");
        let mine = beside(&root).unwrap().join("share/mine");
        std::fs::write(&mine, "mine").unwrap();
        assert!(clear_beside(&root).is_err());
        assert!(mine.exists());
        std::fs::remove_file(&mine).unwrap();
        clear_beside(&root).unwrap();
        assert!(!beside(&root).unwrap().exists());
    }

    #[test]
    fn a_new_copy_that_does_not_run_here_is_not_kept() {
        let tmp = tempfile::tempdir().unwrap();
        let root = tmp.path().join("Headstart");
        copy_at(&root, "echo 0.1.0");
        for (script, why) in [("echo no libwebkit >&2; exit 127", "no libwebkit"), ("echo 0.1.9", "says it is \"0.1.9\"")] {
            let e = unpack(&archive(tmp.path(), script), &root, "0.2.0").unwrap_err().to_string();
            assert!(e.contains(why), "{e}");
            assert!(!beside(&root).unwrap().exists());
        }
    }

    #[test]
    fn root_takes_no_deb_without_a_signed_catalog() {
        let tmp = tempfile::tempdir().unwrap();
        let deb = tmp.path().join("x.deb");
        std::fs::write(&deb, "deb").unwrap();
        let check = || checked_copy(tmp.path(), sign::CATALOG_KEY, &deb, "0.1.0", tmp.path()).unwrap_err().to_string();
        assert!(check().contains("no catalog"), "{}", check());
        std::fs::write(tmp.path().join(crate::package::CATALOG_FILE), "00\n{\"schema\": 1, \"sequence\": 1, \"packages\": []}").unwrap();
        assert!(check().contains("signature"), "{}", check());
        assert!(!tmp.path().join("headstart.deb").exists());
    }
}
