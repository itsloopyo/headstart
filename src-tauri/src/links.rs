// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What Headstart opens outside its own window: a file's folder, and the support pages.

use std::path::PathBuf;

#[tauri::command]
pub fn open_path(path: PathBuf) -> Result<(), String> {
    tauri_plugin_opener::reveal_item_in_dir(&path).map_err(|e| e.to_string())
}

#[derive(Debug, Clone, Copy, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Support {
    Patreon,
    Kofi,
    Sponsors,
    Discord,
}

impl Support {
    fn url(self) -> &'static str {
        match self {
            Support::Patreon => "https://www.patreon.com/itsloopyo",
            Support::Kofi => "https://ko-fi.com/itsloopyo",
            Support::Sponsors => "https://github.com/sponsors/itsloopyo",
            Support::Discord => "https://discord.gg/8H97rteh3b",
        }
    }

    fn open(self) -> Result<(), String> {
        tauri_plugin_opener::open_url(self.url(), None::<&str>).map_err(|e| e.to_string())
    }
}

#[tauri::command]
pub fn open_support_page(site: Support) -> Result<(), String> {
    site.open()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_support_buttons_name_their_sites_as_the_page_sends_them() {
        let site = |s: &str| serde_json::from_value::<Support>(serde_json::json!(s)).unwrap().url();
        assert_eq!(site("patreon"), "https://www.patreon.com/itsloopyo");
        assert_eq!(site("kofi"), "https://ko-fi.com/itsloopyo");
        assert_eq!(site("sponsors"), "https://github.com/sponsors/itsloopyo");
        assert_eq!(site("discord"), "https://discord.gg/8H97rteh3b");
    }

    #[test]
    fn the_window_is_not_granted_the_opener_plugin_s_own_commands() {
        let caps: serde_json::Value = serde_json::from_str(include_str!("../capabilities/default.json")).unwrap();
        let granted = caps["permissions"].as_array().unwrap();
        assert!(!granted.iter().any(|p| p.as_str().is_some_and(|p| p.starts_with("opener:"))), "{granted:?}");
    }
}
