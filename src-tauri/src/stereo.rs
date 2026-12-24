// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The 3D settings as the games are told them: `stereo.settings` in the folder of the games'
//! settings files, which every backend reads again when it changes (native/common/src/stereo/
//! stereo_settings.cpp). It is in that folder because a game from Flatpak sees no other of
//! HeadStart's settings, and is no .ini because each .ini there is a game's own.

use std::ops::RangeInclusive;
use std::path::{Path, PathBuf};

use headstart_core::prefs::store::{read, write_checked};
use serde::{Deserialize, Serialize};

/// Percent of the picture's width.
pub const DEPTH_RANGE: RangeInclusive<f64> = 0.2..=6.0;
pub const POP_OUT_RANGE: RangeInclusive<f64> = 0.2..=4.0;
/// Percent of the picture's width.
pub const HUD_DEPTH_RANGE: RangeInclusive<f64> = -2.0..=2.0;

/// How the two eyes' pictures are drawn for a 3D display.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Output {
    HalfSideBySide,
    FullSideBySide,
    TopBottom,
    RowInterleaved,
    RedCyan,
}

impl Output {
    /// The backends' name for it (native/common/src/stereo/stereo_packing.h).
    fn name(self) -> &'static str {
        match self {
            Output::HalfSideBySide => "half-side-by-side",
            Output::FullSideBySide => "full-side-by-side",
            Output::TopBottom => "top-bottom",
            Output::RowInterleaved => "row-interleaved",
            Output::RedCyan => "red-cyan",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct Stereo {
    /// The game's window is drawn for a 3D display.
    pub enabled: bool,
    pub output: Output,
    /// How far apart the eyes' pictures of the far distance are, in percent of the width.
    pub depth: f64,
    /// How much stands out in front of the screen.
    pub pop_out: f64,
    /// Where the HUD sits: below 0 in front of the screen, above 0 behind it.
    pub hud_depth: f64,
    pub swap_eyes: bool,
}

impl Default for Stereo {
    fn default() -> Self {
        Stereo { enabled: false, output: Output::HalfSideBySide, depth: 2.0, pop_out: 1.0, hud_depth: 0.0, swap_eyes: false }
    }
}

impl Stereo {
    fn text(&self, headset: bool) -> String {
        format!(
            "[Stereo]\nEnabled={}\nOutput={}\nHeadset={headset}\nDepth={}\nPopOut={}\nHudDepth={}\nSwapEyes={}\n",
            self.enabled,
            self.output.name(),
            self.depth,
            self.pop_out,
            self.hud_depth,
            self.swap_eyes
        )
    }
}

/// The file, for the HeadStart whose settings.toml is in `dir`.
pub fn file_in(dir: &Path) -> PathBuf {
    dir.join("games").join("stereo.settings")
}

/// Has the file at `path` hold `stereo`, and with `headset` have the games hand HeadStart each eye's
/// picture as well, which shows them in a VR headset. A file that does already is left alone, and
/// none is made with both off, which is what a game with no file takes it for.
pub fn put(path: &Path, stereo: &Stereo, headset: bool) -> Result<(), String> {
    let text = stereo.text(headset);
    let there = read(path).map_err(|e| e.to_string())?;
    if there.as_deref() == Some(text.as_bytes()) || there.is_none() && !stereo.enabled && !headset {
        return Ok(());
    }
    let folder = path.parent().expect("the 3D settings are in a folder");
    std::fs::create_dir_all(folder).map_err(|e| format!("making {}: {e}", folder.display()))?;
    write_checked(path, there.as_deref(), text.as_bytes()).map_err(|e| e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_defaults_are_3d_off_as_a_backend_with_no_file_has_them() {
        assert_eq!(
            Stereo::default().text(false),
            "[Stereo]\nEnabled=false\nOutput=half-side-by-side\nHeadset=false\nDepth=2\nPopOut=1\nHudDepth=0\nSwapEyes=false\n"
        );
    }

    #[test]
    fn every_output_has_the_backends_name_for_it_and_the_settings() {
        for output in [Output::HalfSideBySide, Output::FullSideBySide, Output::TopBottom, Output::RowInterleaved, Output::RedCyan] {
            let kept = serde_json::to_value(output).unwrap();
            let text = Stereo { output, ..Stereo::default() }.text(false);
            assert!(text.contains(&format!("\nOutput={}\n", kept.as_str().unwrap())), "{text}");
        }
    }

    #[test]
    fn numbers_are_written_with_a_point_and_no_exponent() {
        let s = Stereo { enabled: true, output: Output::TopBottom, depth: 5.75, pop_out: 0.2, hud_depth: -0.00001, swap_eyes: true };
        assert_eq!(s.text(true), "[Stereo]\nEnabled=true\nOutput=top-bottom\nHeadset=true\nDepth=5.75\nPopOut=0.2\nHudDepth=-0.00001\nSwapEyes=true\n");
    }

    #[test]
    fn it_is_in_the_folder_the_games_settings_files_are_in() {
        let games = headstart_core::game_files::Known::from_os().unwrap().games();
        assert_eq!(file_in(&crate::settings::dir().unwrap()), games.join("stereo.settings"));
    }
}
