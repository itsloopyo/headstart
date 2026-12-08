// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The language Headstart is shown in: the one the player chose, or else the system's. It is kept
//! apart from App's locks, since the tray says things while none may be held.

use std::sync::OnceLock;

use headstart_core::locale::{self, Language, Msg};
use parking_lot::RwLock;

use crate::app_settings::SettingsSlot;

static SHOWN: RwLock<Option<&'static Language>> = RwLock::new(None);

/// The language the system is set to. Asked once: Windows changes it at the next sign-in.
pub fn system() -> &'static Language {
    if cfg!(test) {
        return locale::english();
    }
    static SYSTEM: OnceLock<&'static Language> = OnceLock::new();
    SYSTEM.get_or_init(|| locale::for_system(&locale::system_tag()))
}

pub fn shown() -> &'static Language {
    SHOWN.read().unwrap_or_else(locale::english)
}

/// The language code the window shows. A development build may show the pseudo-language, which
/// only the window has: Rust says it in English.
pub fn code(chosen: Option<&str>) -> String {
    let chosen = chosen.filter(|c| cfg!(debug_assertions) || *c != locale::PSEUDO);
    chosen.map_or_else(|| system().code.clone(), str::to_string)
}

/// Takes the language the settings name, or the system's while they cannot be read.
pub fn follow(slot: &SettingsSlot) {
    let chosen = match slot {
        SettingsSlot::Ready(store) => store.file().language(),
        SettingsSlot::Unreadable(_) => None,
    };
    let language = locale::language(&code(chosen)).unwrap_or_else(locale::english);
    *SHOWN.write() = Some(language);
}

/// `msg` in the language Headstart is shown in, for the tray and notifications.
pub fn say(msg: &Msg) -> String {
    msg.said(shown())
}
