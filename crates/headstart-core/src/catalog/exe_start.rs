// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! `[game.no_anticheat]` and `[game.direct_start]`: how a profile says Play starts its game from
//! the game's own executable, around the launcher the store would run.

use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::manifest::glob;

/// How Play starts a game from its own executable, around a launcher, in a way the game
/// supports. Two tables give one:
///
/// - `[game.no_anticheat]`, for a game whose `[game] anticheat` names `eac` or `battleye`: the
///   start goes around its anti-cheat launcher (its own offline or solo mode, an option its
///   developer documents, the executable its EOS bootstrapper's ApplicationPath names), and
///   only a game started so (by Headstart, with no anti-cheat running) is ever loaded into.
/// - `[game.direct_start]`, for a game with neither: the start goes around a launcher that
///   does not start on the player's PC, and the game is loaded into as one started any other way.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ExeStart {
    /// The game's own executable, a path from the install folder.
    pub exe: String,
    /// Its arguments.
    #[serde(default)]
    pub args: Vec<String>,
    /// The folder it starts in, from the install folder; the executable's folder when not given.
    pub dir: Option<String>,
    /// The launcher this start goes around, from the install folder. It must be there: one
    /// that is not means the install is not the one the profile describes.
    pub skips: String,
    /// Why this is a way the game supports being run.
    pub evidence: String,
    /// What online play does when the game is started this way. `[game.no_anticheat]` must
    /// say; `[game.direct_start]` has no key for it, since its start leaves no anti-cheat out.
    pub online: Option<String>,
}

/// Which of the two tables an [`ExeStart`] was read from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum Around {
    AntiCheat,
    Launcher,
}

impl ExeStart {
    pub(super) fn check(&self, source: &str, around: Around, exes: &[String]) -> Result<(), String> {
        let table = match around {
            Around::AntiCheat => "[game.no_anticheat]",
            Around::Launcher => "[game.direct_start]",
        };
        let bad = |what: &str| Err(format!("{source}: {table} {what}"));
        for (key, path) in [("exe", Some(&self.exe)), ("skips", Some(&self.skips)), ("dir", self.dir.as_ref())] {
            let Some(path) = path else { continue };
            if let Err(why) = install_relative(path) {
                return bad(&format!("{key} \"{path}\" {why}"));
            }
        }
        for (key, path) in [("exe", &self.exe), ("skips", &self.skips)] {
            if !path.to_ascii_lowercase().ends_with(".exe") {
                return bad(&format!("{key} \"{path}\" does not name an .exe"));
            }
        }
        let name = file_name(&self.exe);
        if let Some(ac) = crate::guard::anticheat_launcher(name).or_else(|| crate::guard::anticheat_module(name)) {
            return bad(&format!("exe \"{}\" is named as {ac}'s own files are", self.exe));
        }
        if !exes.iter().any(|e| glob(e, name)) {
            return bad(&format!("exe \"{}\" is not an executable [game] exe or also_exe names", self.exe));
        }
        let skipped = file_name(&self.skips);
        if skipped.eq_ignore_ascii_case(name) {
            return bad("skips names the game's own executable");
        }
        if self.evidence.trim().is_empty() {
            return bad("evidence must say why this is a way the game supports being run");
        }
        match (around, self.online.as_deref()) {
            (Around::AntiCheat, None) => bad("needs online, to say what online play does when the game is started this way"),
            (Around::AntiCheat, Some(online)) if online.trim().is_empty() => {
                bad("online must say what online play does when the game is started this way")
            }
            (Around::AntiCheat, Some(_)) => Ok(()),
            (Around::Launcher, Some(_)) => bad("has no key 'online': a start around a launcher leaves no anti-cheat out"),
            (Around::Launcher, None) => match crate::guard::anticheat_launcher(skipped) {
                Some(ac) => bad(&format!(
                    "skips \"{}\" is named as {ac}'s launcher is: a game with anti-cheat says so in [game] anticheat, and a start around it is [game.no_anticheat]",
                    self.skips
                )),
                None => Ok(()),
            },
        }
    }

    /// The executable's path in the install at `root`.
    pub fn exe_in(&self, root: &Path) -> PathBuf {
        join_relative(root, &self.exe)
    }

    /// The launcher's path in the install at `root`.
    pub fn skips_in(&self, root: &Path) -> PathBuf {
        join_relative(root, &self.skips)
    }

    /// The folder the game starts in, in the install at `root`.
    pub fn dir_in(&self, root: &Path) -> PathBuf {
        match &self.dir {
            Some(d) => join_relative(root, d),
            None => {
                let exe = self.exe_in(root);
                exe.parent().expect("the executable is joined onto the install folder").to_path_buf()
            }
        }
    }
}

fn file_name(path: &str) -> &str {
    path.rsplit(['/', '\\']).next().expect("rsplit gives at least one piece")
}

/// Whether `path` is a path from the install folder that stays in it: names split by '/'
/// or '\', none empty, '.' or '..', and no drive or root.
fn install_relative(path: &str) -> Result<(), &'static str> {
    if path.is_empty() {
        return Err("is empty");
    }
    if path.contains(':') || path.starts_with(['/', '\\']) {
        return Err("must be a path from the install folder, not one with a drive or a root");
    }
    if path.split(['/', '\\']).any(|n| n.is_empty() || n == "." || n == "..") {
        return Err("must be names from the install folder down, with no empty, '.' or '..' name");
    }
    Ok(())
}

fn join_relative(root: &Path, path: &str) -> PathBuf {
    path.split(['/', '\\']).fold(root.to_path_buf(), |p, n| p.join(n))
}
