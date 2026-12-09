// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Our BeamNG.drive mod, which its installer puts in BeamNG's user folder rather than beside the
//! game: the mod's archive in mods\, and what the mod writes there as it runs. Its install record
//! is in the game's folder. The mod's uninstall removes those and nothing else
//! (cameraunlock-core scripts/uninstall-body.cmd :compute_deploy_dir,
//! :remove_user_folder_extras).

use std::path::{Path, PathBuf};

use super::disk::{io, join, key, kind_of, Kind};
use super::plan::{distinct_name, Found, Left, Step};
use super::records::{framework, read_state, receipts};
use super::table::{BeamNg, Mod, Role};
use crate::Error;

/// BeamNG's user folder as the mod's installer picks it: `BEAMNG_USER_FOLDER` when it is set,
/// else `current` under BeamNG.drive in the local app data folder
/// (cameraunlock-core scripts/install-body-beamng.cmd:206-215).
pub(super) fn user_folder(local: &Path, set: Option<PathBuf>) -> PathBuf {
    set.unwrap_or_else(|| local.join("BeamNG").join("BeamNG.drive").join("current"))
}

/// Looks for `m` in BeamNG's user folder `user`, for the game in `game`.
pub(super) fn find(m: &Mod, b: &BeamNg, game: &Path, user: &Path, lopari_receipts: &Path) -> Result<Option<Found>, Error> {
    let user = match kind_of(user)? {
        Kind::Missing => return Ok(None),
        Kind::Dir => user.to_path_buf(),
        // A user folder kept on another drive: the files are looked at, and taken out, where it leads.
        Kind::Link => std::fs::canonicalize(user).map_err(io(format!("following {}", user.display())))?,
        Kind::File => return Err(Error::Invalid(format!("{} is a file, not BeamNG's user folder", user.display()))),
    };
    let (mut steps, mut left, mut loads) = (Vec::new(), Vec::new(), Vec::new());
    let mut extras = Vec::new();
    for f in &b.files {
        let p = join(&user, &f.path);
        match below_without_links(&user, &p)? {
            Below::File => {}
            Below::Not => continue,
            Below::Link(at) => {
                left.push(Left { path: p, why: format!("reached through {}, a link to somewhere else, which HeadStart does not go into", at.display()) });
                continue;
            }
        }
        match (f.role, distinct_name(&p)) {
            (Role::Plugin, true) => {
                loads.push(f.path.clone());
                steps.push(Step::Remove { path: p, why: format!("{} installs it under this name", m.repo) });
            }
            (Role::Plugin, false) => left.push(Left { path: p, why: "the mod's uninstall names it, but nothing shows it is the mod's own".into() }),
            _ => extras.push(p),
        }
    }
    if loads.is_empty() {
        return Ok(None);
    }
    // What the mod writes as it runs has a plain name (HeadTracking.log), so it is taken as the
    // mod's only once the mod's archive here has been.
    for p in extras {
        steps.push(Step::Remove { path: p, why: "the mod writes it in BeamNG's user folder as it runs, and its uninstall removes it".into() });
    }
    if let Some(s) = read_state(game)? {
        if s.kind.as_deref().is_some_and(|k| framework(k) == framework("BeamNGUserMods")) {
            steps.push(Step::Remove { path: s.path, why: "the mod's install record, which its uninstall removes last".into() });
        } else {
            left.push(Left { path: s.path, why: "an install record for something other than the BeamNG mod".into() });
        }
    }
    let package = m.repo.trim_end_matches("-headtracking").to_string();
    let mut unsupported = Vec::new();
    for r in receipts(lopari_receipts, game, &[package])? {
        if !r.patches.is_empty() || r.jvm_site {
            unsupported.push("Lopari's receipt records a patched game file or a site JVM config".into());
        }
        steps.push(Step::MoveReceipt { path: r.path, why: "Lopari's record of the install, which Lopari's own uninstall deletes".into() });
    }
    Ok(Some(Found {
        names: vec![m.name.clone()],
        repos: vec![m.repo.clone()],
        root: user,
        game: Some(game.to_path_buf()),
        loads,
        steps,
        left,
        unsupported,
        blocked: Vec::new(),
        place: crate::msg!("oldmod.rust.place.beamng"),
        tidy_folders: false,
    }))
}

enum Below {
    /// A plain file, reached through no junction or link below the user folder.
    File,
    Not,
    /// Reached through this link.
    Link(PathBuf),
}

fn below_without_links(user: &Path, p: &Path) -> Result<Below, Error> {
    let rel = p.strip_prefix(user).expect("joined under the user folder");
    let mut at = user.to_path_buf();
    for c in rel.components() {
        at.push(c);
        match kind_of(&at)? {
            Kind::Missing => return Ok(Below::Not),
            // The player's own links (a mods folder on another drive) are not a fault: what is
            // behind one is not looked at, and BeamNG is not kept from head tracking for it.
            Kind::Link => return Ok(Below::Link(at)),
            Kind::File if key(&at) == key(p) => return Ok(Below::File),
            Kind::File => return Ok(Below::Not),
            Kind::Dir => {}
        }
    }
    Ok(Below::Not)
}
