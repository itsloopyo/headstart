// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The game folder on disk as the plan and the removal look at it: paths compared as Windows
//! compares them, and nothing reached through a junction or link.

use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use crate::Error;

const IMAGE_FILE_MACHINE_I386: u16 = 0x14c;
const IMAGE_FILE_MACHINE_AMD64: u16 = 0x8664;
const IMAGE_FILE_MACHINE_ARM64: u16 = 0xaa64;

/// The system folder a game loads a DLL from when its own folder has none: System32 for a 64-bit
/// executable, SysWOW64 for a 32-bit one, read from the executable's PE header.
pub(super) fn system_dir_for(exe: &Path) -> Result<PathBuf, Error> {
    let mut head = vec![0u8; 4096];
    let n = {
        use std::io::Read;
        let mut f = std::fs::File::open(exe).map_err(io(format!("opening {}", exe.display())))?;
        f.read(&mut head).map_err(io(format!("reading {}", exe.display())))?
    };
    let bad = || Error::Invalid(format!("{} is not a Windows executable Headstart can read the machine of", exe.display()));
    if n < 0x40 || &head[..2] != b"MZ" {
        return Err(bad());
    }
    let pe = u32::from_le_bytes(head[0x3c..0x40].try_into().expect("four bytes")) as usize;
    if pe + 6 > n || &head[pe..pe + 4] != b"PE\0\0" {
        return Err(bad());
    }
    let machine = u16::from_le_bytes([head[pe + 4], head[pe + 5]]);
    let windows = windows_dir(exe)?;
    // Wine's prefixes name the folders in lower case, and Linux compares case.
    let (wow, native) = if cfg!(windows) { ("SysWOW64", "System32") } else { ("syswow64", "system32") };
    match machine {
        IMAGE_FILE_MACHINE_I386 => Ok(windows.join(wow)),
        IMAGE_FILE_MACHINE_AMD64 | IMAGE_FILE_MACHINE_ARM64 => Ok(windows.join(native)),
        other => Err(Error::Invalid(format!("{} is for machine 0x{other:x}, which Headstart does not know", exe.display()))),
    }
}

/// The Windows folder the game runs with: this PC's.
#[cfg(windows)]
fn windows_dir(_exe: &Path) -> Result<PathBuf, Error> {
    Ok(PathBuf::from(std::env::var_os("SystemRoot").ok_or_else(|| Error::Invalid("SystemRoot is not set".into()))?))
}

/// The Windows folder the game runs with on Linux: the one in the Wine prefix Proton made for
/// it, `steamapps/compatdata/<app id>/pfx/drive_c/windows` in the game's own library, which
/// holds a file for each DLL Wine has built in. Only a Steam game's prefix is found.
#[cfg(not(windows))]
fn windows_dir(exe: &Path) -> Result<PathBuf, Error> {
    let unknown = |why: String| Error::Invalid(format!("Headstart could not find the Wine prefix {} runs in: {why}", exe.display()));
    let app = crate::stores::steam_app_id(exe).map_err(unknown)?.ok_or_else(|| unknown("it is not a Steam game".into()))?;
    let steamapps = exe
        .ancestors()
        .find(|a| a.file_name().is_some_and(|n| n == "steamapps"))
        .ok_or_else(|| unknown("it is not in a Steam library".into()))?;
    let windows = steamapps.join("compatdata").join(app.id.to_string()).join("pfx/drive_c/windows");
    if !windows.is_dir() {
        return Err(unknown(format!("{} is not there; start the game once through Steam so Proton makes it", windows.display())));
    }
    Ok(windows)
}

/// Every component of `p` below `root` is a plain folder, not a junction or link: a file reached
/// through one is outside the game folder, whatever its path says.
pub(super) fn no_link_between(root: &Path, p: &Path) -> Result<(), Error> {
    let rel = p.strip_prefix(root).map_err(|_| Error::Invalid(format!("{} is not inside {}", p.display(), root.display())))?;
    let mut at = root.to_path_buf();
    for c in rel.components() {
        at.push(c);
        if matches!(kind_of(&at)?, Kind::Link) {
            return Err(Error::Invalid(format!("{} is a link to somewhere else, which Headstart does not go into", at.display())));
        }
    }
    Ok(())
}

pub(super) fn io(what: String) -> impl FnOnce(std::io::Error) -> Error {
    move |source| Error::Io { what, source }
}

pub(super) fn sha256_file(p: &Path) -> Result<String, Error> {
    let bytes = std::fs::read(p).map_err(io(format!("reading {}", p.display())))?;
    Ok(format!("{:x}", Sha256::digest(&bytes)))
}

pub(super) fn join(root: &Path, rel: &str) -> PathBuf {
    rel.split(['/', '\\']).filter(|c| !c.is_empty()).fold(root.to_path_buf(), |p, c| p.join(c))
}

/// A path as Windows compares it: without case, with `\`.
pub(super) fn key(p: &Path) -> String {
    p.to_string_lossy().replace('/', "\\").trim_end_matches('\\').to_lowercase()
}

/// `p` is `base` or inside it, compared without case.
pub(super) fn within(p: &Path, base: &Path) -> bool {
    let (p, b) = (key(p), key(base));
    p == b || p.starts_with(&format!("{b}\\"))
}

/// What is at `p`, without following a link: a junction or symbolic link is never walked into
/// or taken as a file of ours.
pub(super) enum Kind {
    Missing,
    File,
    Dir,
    Link,
}

pub(super) fn kind_of(p: &Path) -> Result<Kind, Error> {
    match std::fs::symlink_metadata(p) {
        Ok(m) if m.file_type().is_symlink() || is_reparse(&m) => Ok(Kind::Link),
        Ok(m) if m.is_dir() => Ok(Kind::Dir),
        Ok(_) => Ok(Kind::File),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Kind::Missing),
        Err(e) => Err(io(format!("looking at {}", p.display()))(e)),
    }
}

#[cfg(windows)]
fn is_reparse(m: &std::fs::Metadata) -> bool {
    use std::os::windows::fs::MetadataExt;
    const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;
    m.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0
}

#[cfg(not(windows))]
fn is_reparse(_: &std::fs::Metadata) -> bool {
    false
}

pub(super) fn is_file(p: &Path) -> Result<bool, Error> {
    Ok(matches!(kind_of(p)?, Kind::File))
}

/// Every file under `dir`, refusing a link inside it. A folder that is not there holds nothing.
pub(super) fn walk(dir: &Path) -> Result<Vec<PathBuf>, Error> {
    let mut out = Vec::new();
    match kind_of(dir)? {
        Kind::Missing => return Ok(out),
        Kind::File => return Err(Error::Invalid(format!("{} is a file, not a folder", dir.display()))),
        Kind::Link => return Err(Error::Invalid(format!("{} is a link to somewhere else, which Headstart does not go into", dir.display()))),
        Kind::Dir => {}
    }
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        for e in std::fs::read_dir(&d).map_err(io(format!("listing {}", d.display())))? {
            let p = e.map_err(io(format!("listing {}", d.display())))?.path();
            match kind_of(&p)? {
                Kind::Dir => stack.push(p),
                Kind::File => out.push(p),
                Kind::Link => return Err(Error::Invalid(format!("{} is a link to somewhere else, which Headstart does not go into", p.display()))),
                Kind::Missing => {}
            }
        }
    }
    out.sort();
    Ok(out)
}
