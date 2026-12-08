// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The standalone itsloopyo `*-headtracking` mods, put in a game folder by their own
//! installers or by Lopari, which Headstart supersedes. `find` tells whether one is installed
//! beside a game Headstart handles and works out how to take it out; `uninstall` does it, keeping
//! every file it touches so the removal can be undone.
//!
//! What counts as one of ours comes from `data/old-mods.json`, generated from the mod repos by
//! `pixi run old-mods-table`: the files each mod's launcher-manifest.json and uninstall.cmd
//! name, the files of the loaders they vendor with each one's SHA-256, and the SHA-256 of every
//! build of their binaries the repos hold. On this machine, a `.headtracking-state.json` the
//! installers leave and Lopari's receipts add to that.
//!
//! Only files shown to be ours come out, one at a time. A loader (BepInEx, MelonLoader,
//! REFramework, an ASI loader) comes out only when a state file or Lopari's receipt says the
//! mod installed it and nothing else of the player's loads through it, and then only the files
//! that are byte for byte what it installed.
//!
//! The Outer Wilds mod is the exception to "beside a game": Outer Wilds Mod Manager puts it in
//! OWML's Mods folder in the roaming app data, and `owml` looks for it there.
//! The BeamNG.drive mod is the other: its installer puts it in BeamNG's user folder, and
//! `beamng` looks for it there.

mod beamng;
mod disk;
mod owml;
mod plan;
mod records;
mod table;
mod uninstall;

pub use plan::{carries_mark, find, Found, Left, Step};
pub use uninstall::{uninstall, Done};

#[cfg(test)]
mod tests;
#[cfg(test)]
mod tests_undo;
