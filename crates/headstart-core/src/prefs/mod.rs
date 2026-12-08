// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Player options: Defaults.ini, the per-user file of values every game follows unless it
//! sets its own, and each game's own settings file, where `game_files` puts it
//! (`%APPDATA%\com.cameraunlock.desktop\games\<exe stem>.ini` unless a data-dir file beside the backend
//! DLL names another folder). Both are cameraunlock-core's canonical INI format
//! (docs/canonical-config.md).
//!
//! Ported from Lopari's prefs module (itsloopyo/lopari, src-tauri/src/prefs): the reader and
//! editor, the codecs, the key table, Defaults.ini's rows and rules, and the runners that hold
//! them to core's shared fixtures are Lopari's, cut down to what Headstart reads and writes.

pub mod codec;
pub mod defaults;
pub mod defaults_file;
pub mod game;
pub mod ini;
pub mod keys;
pub mod profile;
pub(crate) mod store;

#[cfg(test)]
mod fixtures;
