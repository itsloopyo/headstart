// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Whether Windows Firewall lets a tracker on another device reach HeadStart, and the rule that
//! does. Only headstart.exe receives from the network (the games' backends get their poses from
//! it over 127.0.0.1, which the firewall leaves alone), so one rule for that program holds for
//! every player's port, whichever port the player picks.

mod verdict;
#[cfg(windows)]
mod windows;

pub use verdict::Verdict;
#[cfg(windows)]
pub use windows::{allow, has_rule, look, remove, Error};
