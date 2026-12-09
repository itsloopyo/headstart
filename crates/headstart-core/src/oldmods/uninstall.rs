// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Carries out the steps `find` planned, keeping a checked copy of every file it touches and
//! logging each step once it is done.

use std::collections::BTreeSet;
use std::io::Write;
use std::path::{Component, Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use serde::Serialize;

use super::disk::{io, key, kind_of, no_link_between, sha256_file, within, Kind};
use super::plan::{Found, Step};
use crate::Error;

/// UTC, as the log writes it.
pub(super) fn timestamp(t: SystemTime) -> String {
    let secs = t.duration_since(UNIX_EPOCH).expect("the clock is after 1970").as_secs() as i64;
    let (days, rem) = (secs.div_euclid(86400), secs.rem_euclid(86400));
    // Howard Hinnant's civil_from_days.
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}Z", rem / 3600, rem % 3600 / 60, rem % 60)
}

/// What `uninstall` did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Done {
    /// Where every file it touched was kept, laid out as under `Found::root`.
    pub kept: PathBuf,
    pub log: PathBuf,
    pub files: usize,
}

/// A folder of its own under `keep` for this removal, never one an earlier removal used.
fn new_keep_folder(keep: &Path, name: &str) -> Result<PathBuf, Error> {
    std::fs::create_dir_all(keep).map_err(io(format!("making {}", keep.display())))?;
    for n in 1.. {
        let dir = keep.join(if n == 1 { name.to_string() } else { format!("{name}-{n}") });
        match std::fs::create_dir(&dir) {
            Ok(()) => return Ok(dir),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(io(format!("making {}", dir.display()))(e)),
        }
    }
    unreachable!("the counter runs until a folder is made")
}

/// Carries out `found.steps`. Each file is copied under `keep/<repo>-<time>/` (its path
/// relative to `found.root`, one in `found.game` under `game-folder/`, a Lopari receipt under
/// `lopari-receipts/`) and the copy checked before the file is touched, and a line for each
/// goes to `keep/removed.log` once it is done. Stops at the first step that fails, naming it;
/// what was done before it is logged. Refuses a mod whose installer did something Headstart
/// does not undo (`found.unsupported`), or one something on disk stops (`found.blocked`).
pub fn uninstall(found: &Found, keep: &Path, now: SystemTime) -> Result<Done, Error> {
    if !found.unsupported.is_empty() {
        return Err(Error::Invalid(format!("HeadStart does not take {} out itself: {}", found.names.join(" and "), found.unsupported.join("; "))));
    }
    if !found.blocked.is_empty() {
        return Err(Error::Invalid(found.blocked.iter().map(ToString::to_string).collect::<Vec<_>>().join(" ")));
    }
    refuse_links(found)?;
    let kept = new_keep_folder(keep, &format!("{}-{}", found.repos.join("+"), timestamp(now).replace(':', "")))?;
    let log_path = keep.join("removed.log");
    let file = std::fs::OpenOptions::new().create(true).append(true).open(&log_path).map_err(io(format!("opening {}", log_path.display())))?;
    let mut log = Log { path: log_path, file };
    let root = &found.root;
    let game = found.game.as_deref();
    log.line(format!("taking {} out of {}, keeping what is touched in {}", found.names.join(" and "), root.display(), kept.display()))?;
    let mut files = 0;
    let mut emptied = BTreeSet::new();
    for step in &found.steps {
        match step {
            Step::Remove { path, why } | Step::MoveReceipt { path, why } => {
                match kind_of(path)? {
                    Kind::Missing => {
                        log.line(format!("already gone: {}", path.display()))?;
                        continue;
                    }
                    Kind::File => {}
                    _ => return Err(Error::Invalid(format!("{} is no longer a plain file, so HeadStart stopped before it", path.display()))),
                }
                let (dst, h) = keep_copy(path, root, game, &kept)?;
                std::fs::remove_file(path).map_err(io(format!("removing {}", path.display())))?;
                files += 1;
                if matches!(step, Step::MoveReceipt { .. }) {
                    log.line(format!("moved Lopari's receipt {} (sha256 {h}) to {}: {why}", path.display(), dst.display()))?;
                } else {
                    emptied.insert(path.parent().expect("a file is in a folder").to_path_buf());
                    log.line(format!("removed {} (sha256 {h}), kept at {}: {why}", path.display(), dst.display()))?;
                }
            }
            Step::Restore { path, backup, why } => files += restore(path, backup, why, root, game, &kept, &mut log)?,
            Step::Rewrite { path, was, content, why } => {
                if !matches!(kind_of(path)?, Kind::File) {
                    return Err(Error::Invalid(format!("{} is no longer a plain file, so HeadStart stopped before it", path.display())));
                }
                let (dst, h) = keep_copy(path, root, game, &kept)?;
                if h != *was {
                    return Err(Error::Invalid(format!("{} changed after HeadStart looked at it, so HeadStart stopped before it", path.display())));
                }
                rewrite(path, content)?;
                files += 1;
                log.line(format!("rewrote {} (was sha256 {h}, kept at {}): {why}", path.display(), dst.display()))?;
            }
        }
    }
    if found.tidy_folders {
        remove_emptied_folders(emptied, root, &mut log)?;
    }
    log.line(format!("done: {files} files kept in {}", kept.display()))?;
    Ok(Done { kept, log: log.path, files })
}

/// `removed.log`: a line for each thing done, with the time it was done.
struct Log {
    path: PathBuf,
    file: std::fs::File,
}

impl Log {
    fn line(&mut self, text: String) -> Result<(), Error> {
        writeln!(self.file, "{} {text}", timestamp(SystemTime::now())).map_err(io(format!("writing {}", self.path.display())))
    }
}

/// Nothing is touched when any step's path goes through a link out of `found.root`, or out of
/// `found.game` for a file in the game's folder.
fn refuse_links(found: &Found) -> Result<(), Error> {
    for step in &found.steps {
        let paths: Vec<&Path> = match step {
            Step::Restore { path, backup, .. } => vec![path, backup],
            Step::Remove { path, .. } | Step::Rewrite { path, .. } => vec![path],
            Step::MoveReceipt { .. } => vec![],
        };
        for p in paths {
            match &found.game {
                Some(g) if !within(p, &found.root) && within(p, g) => no_link_between(g, p)?,
                _ => no_link_between(&found.root, p)?,
            }
        }
    }
    Ok(())
}

/// Writes `content` over `path` by a rename over it, so the file is never half written.
fn rewrite(path: &Path, content: &[u8]) -> Result<(), Error> {
    let mut tmp = path.as_os_str().to_owned();
    tmp.push(".headstart-new");
    let tmp = PathBuf::from(tmp);
    std::fs::write(&tmp, content).map_err(io(format!("writing {}", tmp.display())))?;
    if let Err(e) = std::fs::rename(&tmp, path) {
        let left = match std::fs::remove_file(&tmp) {
            Ok(()) => String::new(),
            Err(r) => format!("; {} is left beside it ({r})", tmp.display()),
        };
        return Err(Error::Invalid(format!("moving {} over {}: {e}{left}", tmp.display(), path.display())));
    }
    Ok(())
}

/// Copies `p` under `kept` and checks the copy. Returns where it went and the file's SHA-256.
fn keep_copy(p: &Path, root: &Path, game: Option<&Path>, kept: &Path) -> Result<(PathBuf, String), Error> {
    let rel = if within(p, root) {
        p.strip_prefix(root).map_err(|_| Error::Invalid(format!("{} is not inside {} as written", p.display(), root.display())))?.to_path_buf()
    } else if let Some(g) = game.filter(|g| within(p, g)) {
        Path::new("game-folder").join(p.strip_prefix(g).map_err(|_| Error::Invalid(format!("{} is not inside {} as written", p.display(), g.display())))?)
    } else {
        let game = p.parent().and_then(Path::file_name).ok_or_else(|| Error::Invalid(format!("{} is not in a receipts folder", p.display())))?;
        Path::new("lopari-receipts").join(game).join(p.file_name().expect("a file path has a name"))
    };
    if rel.components().any(|c| !matches!(c, Component::Normal(_))) {
        return Err(Error::Invalid(format!("{} is not inside {}", p.display(), root.display())));
    }
    let dst = kept.join(&rel);
    let parent = dst.parent().expect("a kept file is in a folder");
    std::fs::create_dir_all(parent).map_err(io(format!("making {}", parent.display())))?;
    if dst.exists() {
        return Err(Error::Invalid(format!("{} is kept already; HeadStart does not write over a kept file", dst.display())));
    }
    std::fs::copy(p, &dst).map_err(io(format!("copying {} to {}", p.display(), dst.display())))?;
    let (a, b) = (sha256_file(p)?, sha256_file(&dst)?);
    if a != b {
        return Err(Error::Invalid(format!("the copy of {} kept at {} does not match it", p.display(), dst.display())));
    }
    Ok((dst, a))
}

/// Puts the game's original back from `backup` over the mod's file at `path`. Returns how many
/// files it kept a copy of.
fn restore(path: &Path, backup: &Path, why: &str, root: &Path, game: Option<&Path>, kept: &Path, log: &mut Log) -> Result<usize, Error> {
    let live = match kind_of(path)? {
        Kind::File => Some(keep_copy(path, root, game, kept)?),
        Kind::Missing => None,
        _ => return Err(Error::Invalid(format!("{} is no longer a plain file, so HeadStart stopped before it", path.display()))),
    };
    let (bdst, bh) = keep_copy(backup, root, game, kept)?;
    // One rename, which replaces the mod's file: the game is never left without
    // the file, and a failure leaves the mod's file in place.
    std::fs::rename(backup, path).map_err(io(format!("moving {} back over {}", backup.display(), path.display())))?;
    let mut files = 1;
    match live {
        Some((dst, h)) => {
            files += 1;
            log.line(format!("replaced {} (sha256 {h}), kept at {}: {why}", path.display(), dst.display()))?;
        }
        None => log.line(format!("{} was already gone: {why}", path.display()))?,
    }
    let now_h = sha256_file(path)?;
    log.line(format!("put back {} from {} (now sha256 {now_h}); the backup was kept at {}", path.display(), backup.display(), bdst.display()))?;
    if now_h != bh {
        return Err(Error::Invalid(format!("{} does not match the backup it was put back from", path.display())));
    }
    Ok(files)
}

/// Removes the folders that are empty now that the mod's files are out, up to `root`.
fn remove_emptied_folders(emptied: BTreeSet<PathBuf>, root: &Path, log: &mut Log) -> Result<(), Error> {
    for d in emptied.into_iter().rev() {
        let mut d = d;
        while within(&d, root) && key(&d) != key(root) && matches!(kind_of(&d)?, Kind::Dir) && std::fs::read_dir(&d).map_err(io(format!("listing {}", d.display())))?.next().is_none() {
            std::fs::remove_dir(&d).map_err(io(format!("removing the empty folder {}", d.display())))?;
            log.line(format!("removed the empty folder {}", d.display()))?;
            d = d.parent().expect("a folder inside root has a parent").to_path_buf();
        }
    }
    Ok(())
}
