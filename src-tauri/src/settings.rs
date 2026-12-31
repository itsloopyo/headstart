// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's own settings, in `settings.toml` in Headstart's app data folder. The file holds
//! only what the player chose: every setting is optional, and a missing one takes its
//! default from here. It carries a version, every value is checked as it is read, a key
//! Headstart does not know is an error, and it is written to a temporary file that is then
//! renamed over it. A change is refused when the file was edited by hand since Headstart last
//! read or wrote it.

mod checked;
mod edit;
mod legacy;
mod view;
#[cfg(test)]
mod tests;

use std::collections::BTreeMap;
use std::io::Write;
use std::path::{Path, PathBuf};

use headshot::output::WEBCAM_SMOOTHING;
use headshot::smoothing::{Engine, EXTERNAL_TRACKER_KNOB};
use headshot::tracker::DEFAULT_FOV_DEG;
use headstart_core::freelook::Tuning;
use headstart_core::opentrack::DEFAULT_PORT;
use headshot::camera_fov::listed_fov;
use headshot::response::{Curve, Points};
use headstart_webcam::response::{Axes, Axis};
use headstart_webcam::session::MoveFilter;
use serde::{Deserialize, Serialize};

use checked::{Amount, AppKey, ArtIds, CountsPerDegree, CurveSide, Fov, GameKeys, LanguageCode, Port, SendPort, Sensitivity};
use checked::{StereoDepth, StereoHudDepth, StereoPopOut, VrHeight, VrResolution, VrTurnAt};
pub use checked::Players;
pub use edit::{Edit, Key, Setting};
use legacy::carry_over;
pub use view::{AxisResponseValues, MouseLookValues, View, WebcamValues};
use view::StereoSet;
use view::{MouseLookSet, TrackerSmoothingSet, TrackerSmoothingValues, WebcamSet};

use crate::stereo::{self, Output, Stereo};
use crate::vr::{self, Mode, Vr};

/// Tauri's bundle identifier, which names the app data folders (tauri.conf.json).
pub const BUNDLE_ID: &str = "com.cameraunlock.desktop";
/// The shape of the file. It goes up with any change to the shape, an added key included,
/// so an older Headstart given a newer file says so instead of naming a key it never heard of.
pub const VERSION: i64 = 26;
const FILE_NAME: &str = "settings.toml";
const HEADER: &str = "# HeadStart's settings. HeadStart rewrites this file when a setting changes, so comments added here are not kept.\n";

/// Players two to eight use the seven ports after the tracker port.
pub const MAX_TRACKER_PORT: u16 = 65528;
pub const FOV_RANGE: std::ops::RangeInclusive<f64> = 30.0..=120.0;

fn roaming() -> Result<PathBuf, String> {
    dirs::config_dir().ok_or_else(|| "Windows gave HeadStart no roaming app data folder".to_string())
}

/// Headstart's roaming app data folder: settings.toml, and what the webcam session keeps.
pub fn dir() -> Result<PathBuf, String> {
    Ok(roaming()?.join(BUNDLE_ID))
}

pub fn path_in(dir: &Path) -> PathBuf {
    dir.join(FILE_NAME)
}

/// Where settings.toml is.
pub fn path() -> Result<PathBuf, String> {
    dir().map(|d| path_in(&d))
}

/// The settings file Headstart kept before settings.toml.
pub fn legacy_path() -> Result<PathBuf, String> {
    Ok(roaming()?.join("Headstart").join("settings.json"))
}

/// Reads settings.toml, as Headstart's start does. With no settings.toml yet, the choices in
/// the settings.json an earlier Headstart kept are carried over once.
pub fn load() -> Result<Store, LoadError> {
    let path = path().map_err(|message| LoadError::Unreadable { path: format!(r"%APPDATA%\{BUNDLE_ID}\{FILE_NAME}"), message })?;
    let legacy = legacy_path().map_err(|message| LoadError::Unreadable { path: r"%APPDATA%\Headstart\settings.json".into(), message })?;
    Store::load_carrying(path, &legacy)
}

/// The file as written, version 2. Every table and value is optional.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct File {
    pub version: i64,
    /// The language the player picked; missing is the system's.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub language: Option<LanguageCode>,
    /// Missing until the player turns Auto head tracking on or back off; missing is off.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub auto_mode: Option<bool>,
    /// The key that recenters the webcam, whichever app is in front.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub recenter_key: Option<AppKey>,
    /// True once the player puts the Games page's games in one list; missing is grouped by installed and not.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub one_game_list: Option<bool>,
    /// True once the player sorts the Games page's games newest first; missing is by name.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub newest_first: Option<bool>,
    /// The games the player marked with the heart, which the Games page lists before the others.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub favourite_games: Option<GameKeys>,
    /// The messages in front of a game the player turned off with "Don't tell me again" (`alert`):
    /// why Auto head tracking left the game alone, by its game key, and that it runs its Linux build, by
    /// its game key after `linux:` (`linux_build::quiet_key`).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub quiet_games: Option<GameKeys>,
    /// The games Play puts HeadStart's plugin in, which the player set up after the warning about
    /// TruckersMP (`plugin_games`).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub plugin_games: Option<GameKeys>,
    /// The games whose package takes its pre-releases too (`packages::follow_prereleases`).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub prerelease_games: Option<GameKeys>,
    /// False once the player has the window's close button quit Headstart; missing keeps it in the tray.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub close_to_tray: Option<bool>,
    /// True once Headstart has said, the first time its window was closed, that it is still in the tray.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub told_about_tray: Option<bool>,
    /// True once Headstart has said, the first time its window was closed where there is no tray,
    /// that it is still running, minimized.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub told_about_minimize: Option<bool>,
    /// False once the player has turned off Headstart updating itself; missing is on.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub update_automatically: Option<bool>,
    /// True once the player has turned on testing updates, a hidden setting: Headstart updates to
    /// a pre-release too.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub test_updates: Option<bool>,
    /// False once the player has turned off the warning on every page that Windows Firewall may
    /// block a tracker; missing is on. The Tracker page says it either way.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub firewall_warning: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tracker: Option<TrackerTable>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub webcam: Option<WebcamTable>,
    /// By executable name in lower case.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub mouse_look: Option<BTreeMap<String, MouseLookTable>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub old_mods: Option<OldModsTable>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub box_art: Option<BoxArtTable>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub stereo: Option<StereoTable>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub vr: Option<VrTable>,
}

/// Games drawn in 3D, for every game HeadStart is in at once.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct StereoTable {
    /// Missing is off.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub enabled: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub output: Option<Output>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub depth: Option<StereoDepth>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pop_out: Option<StereoPopOut>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub hud_depth: Option<StereoHudDepth>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub swap_eyes: Option<bool>,
}

/// Games shown in a VR headset. Of these the games are told only whether it is on.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct VrTable {
    /// Missing until the player first turns it on; missing is off.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub enabled: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub mode: Option<Mode>,
    /// The key that jumps between VR and flat in a game.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub key: Option<AppKey>,
    /// Missing is on.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub headset_tracking: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub resolution: Option<VrResolution>,
    /// Missing is on.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub automatic_resolution: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub turn_at: Option<VrTurnAt>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub height: Option<VrHeight>,
}

/// The Games page's offer to download box art from Steam or the Microsoft Store.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct BoxArtTable {
    /// False once the player ticks Don't ask again; asked when missing.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ask: Option<bool>,
    /// The games already offered, by art id, so the page asks again only for new ones.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub offered: Option<ArtIds>,
}

/// The games whose old standalone head tracking mod the player chose to keep beside Headstart,
/// so Headstart stops offering to uninstall it.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct OldModsTable {
    pub keep: GameKeys,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct TrackerTable {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub port: Option<Port>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub smoothing: Option<TrackerSmoothing>,
    /// Whether the webcam's response shapes player one's poses from other trackers too; missing
    /// is off, as most trackers have curves of their own.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub response: Option<bool>,
}

/// Accela for trackers other than Headstart's webcam, run by each game's backend after its jump
/// gate. Off for every player unless listed: a tracker may smooth already.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct TrackerSmoothing {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub players: Option<Players>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub amount: Option<Amount>,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WebcamTable {
    /// The camera's Media Foundation symbolic link, which only means something on this PC.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub camera: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub fov_deg: Option<Fov>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub smoothing: Option<WebcamSmoothing>,
    /// Whether the window asks the player to pick a webcam when several are plugged in and none was chosen, or the chosen one is not plugged in.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ask_camera: Option<bool>,
    /// Whether the webcam starts by itself while a game Headstart turned on runs; missing is on.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub auto_start: Option<bool>,
    /// A port on this PC the webcam's poses go to instead of Headstart's tracker port, for
    /// another app listening there.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub send_port: Option<SendPort>,
    /// Whether the camera's tilt is measured as the webcam starts and the centre levelled by
    /// it; missing is on.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub camera_tilt: Option<bool>,
    /// Whether other apps can pick the running webcam's picture as HeadStart Camera; missing is off.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub share: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub response: Option<WebcamResponse>,
}

/// How far each axis of the webcam's pose goes for how far the head went, applied after the
/// smoothing. A missing axis goes out as tracked.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WebcamResponse {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub yaw: Option<WebcamAxisResponse>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pitch: Option<WebcamAxisResponse>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub roll: Option<WebcamAxisResponse>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub x: Option<WebcamAxisResponse>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub y: Option<WebcamAxisResponse>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub z: Option<WebcamAxisResponse>,
}

impl WebcamResponse {
    fn axis(&self, axis: Axis) -> Option<&WebcamAxisResponse> {
        match axis {
            Axis::Yaw => &self.yaw,
            Axis::Pitch => &self.pitch,
            Axis::Roll => &self.roll,
            Axis::X => &self.x,
            Axis::Y => &self.y,
            Axis::Z => &self.z,
        }
        .as_ref()
    }

    /// The axis as the file holds it, None for one that goes out as tracked.
    fn slot_mut(&mut self, axis: Axis) -> &mut Option<WebcamAxisResponse> {
        match axis {
            Axis::Yaw => &mut self.yaw,
            Axis::Pitch => &mut self.pitch,
            Axis::Roll => &mut self.roll,
            Axis::X => &mut self.x,
            Axis::Y => &mut self.y,
            Axis::Z => &mut self.z,
        }
    }

    fn axis_mut(&mut self, axis: Axis) -> &mut WebcamAxisResponse {
        self.slot_mut(axis).get_or_insert_with(Default::default)
    }

    fn axes_mut(&mut self) -> [&mut Option<WebcamAxisResponse>; 6] {
        [&mut self.yaw, &mut self.pitch, &mut self.roll, &mut self.x, &mut self.y, &mut self.z]
    }
}

/// One axis of the webcam's response: rotation in degrees, position in centimetres.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WebcamAxisResponse {
    /// What the curve gives is multiplied by this; missing is 1.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sensitivity: Option<Sensitivity>,
    /// False once each direction has its own side of the curve; missing is true, and both use `pos`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub linked: Option<bool>,
    /// The curve as `[head, out]` pairs from the centre outward; a missing side goes out as it came in.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pos: Option<CurveSide>,
    /// The side for values below zero.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub neg: Option<CurveSide>,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WebcamSmoothing {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub engine: Option<Engine>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub amount: Option<Amount>,
    /// How firmly Headlock holds an axis the head is not moving while it moves another, 0 not at all.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub moves: Option<Amount>,
    /// The filter that smooths a moving head after Headlock, and its amount.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub move_filter: Option<MoveFilter>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub move_amount: Option<Amount>,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct MouseLookTable {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub counts_per_degree: Option<CountsPerDegree>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub invert_yaw: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub invert_pitch: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pause_on_cursor: Option<bool>,
}

impl File {
    /// The language the player picked, by its code; None follows the system.
    pub fn language(&self) -> Option<&str> {
        self.language.as_ref().map(LanguageCode::get)
    }

    pub fn auto_on(&self) -> bool {
        self.auto_mode == Some(true)
    }

    /// The window's close button hides Headstart to the tray rather than quitting it.
    pub fn close_to_tray(&self) -> bool {
        self.close_to_tray != Some(false)
    }

    /// Headstart downloads its own newer version and installs it at its next start.
    pub fn update_automatically(&self) -> bool {
        self.update_automatically != Some(false)
    }

    pub fn firewall_warning(&self) -> bool {
        self.firewall_warning != Some(false)
    }

    pub fn test_updates(&self) -> bool {
        self.test_updates == Some(true)
    }

    pub fn told_about_tray(&self) -> bool {
        self.told_about_tray == Some(true)
    }

    pub fn told_about_minimize(&self) -> bool {
        self.told_about_minimize == Some(true)
    }

    /// The webcam may start by itself, whether the game was turned on by Auto head tracking or by hand.
    pub fn webcam_auto_on(&self) -> bool {
        self.webcam.as_ref().and_then(|w| w.auto_start) != Some(false)
    }

    /// The recenter key's canonical text, `recenter::DEFAULT_KEY` where the player set none.
    pub fn recenter_key(&self) -> &str {
        self.recenter_key.as_ref().map_or(crate::recenter::DEFAULT_KEY, |k| k.get())
    }

    /// The player turned on this game's pre-release versions (`prerelease_games`).
    pub fn prerelease_game(&self, game: &str) -> bool {
        self.prerelease_games.as_ref().is_some_and(|g| g.get().iter().any(|k| k.get() == game))
    }

    /// The player set this game up for HeadStart's plugin (`plugin_games`).
    pub fn plugin_game(&self, game: &str) -> bool {
        self.plugin_games.as_ref().is_some_and(|g| g.get().iter().any(|k| k.get() == game))
    }

    /// The player turned off the message in front of a game under this key (`quiet_games`).
    pub fn quiet_game(&self, game: &str) -> bool {
        self.quiet_games.as_ref().is_some_and(|g| g.get().iter().any(|k| k.get() == game))
    }

    /// The player chose to keep this game's old standalone head tracking mod beside Headstart.
    pub fn keeps_old_mod(&self, game: &str) -> bool {
        self.old_mods.as_ref().is_some_and(|t| t.keep.get().iter().any(|k| k.get() == game))
    }

    pub fn tracker_port(&self) -> u16 {
        self.tracker.as_ref().and_then(|t| t.port).map_or(DEFAULT_PORT, Port::get)
    }

    /// Whether the webcam's response shapes other trackers' poses too.
    pub fn tracker_response(&self) -> bool {
        self.tracker.as_ref().and_then(|t| t.response).unwrap_or(false)
    }

    /// The tracker smoothing: which players, how much, and what the player set of it.
    pub fn tracker_smoothing(&self) -> TrackerSmoothingValues {
        let s = self.tracker.as_ref().and_then(|t| t.smoothing.as_ref());
        let players = s.and_then(|s| s.players.as_ref());
        let amount = s.and_then(|s| s.amount);
        TrackerSmoothingValues {
            players: players.map_or_else(Vec::new, |p| p.get().to_vec()),
            amount: amount.map_or(EXTERNAL_TRACKER_KNOB, Amount::get),
            set: TrackerSmoothingSet { players: players.is_some(), amount: amount.is_some() },
        }
    }

    /// What `tracker_smoothing` says of one player, without the list: whether the player is
    /// in it, and the amount.
    pub fn tracker_smoothing_for(&self, player: u8) -> (bool, f64) {
        let s = self.tracker.as_ref().and_then(|t| t.smoothing.as_ref());
        let listed = s.and_then(|s| s.players.as_ref()).is_some_and(|p| p.get().contains(&player));
        (listed, s.and_then(|s| s.amount).map_or(EXTERNAL_TRACKER_KNOB, Amount::get))
    }

    /// The webcam settings, with the field of view for the chosen camera.
    pub fn webcam(&self) -> WebcamValues {
        let camera = self.webcam.as_ref().and_then(|w| w.camera.as_deref());
        self.webcam_on(camera)
    }

    /// The webcam settings, with the field of view for `camera`: the one a session runs on,
    /// which Auto webcam picks when none is chosen.
    pub fn webcam_on(&self, camera: Option<&str>) -> WebcamValues {
        let (no_table, no_smoothing) = (WebcamTable::default(), WebcamSmoothing::default());
        let w = self.webcam.as_ref().unwrap_or(&no_table);
        let s = w.smoothing.as_ref().unwrap_or(&no_smoothing);
        let fov_listed = camera.and_then(listed_fov);
        WebcamValues {
            camera: w.camera.clone(),
            fov_deg: w.fov_deg.map(Fov::get).or(fov_listed.map(|l| l.fov_deg)).unwrap_or(DEFAULT_FOV_DEG),
            fov_listed,
            smoothing: s.amount.map_or(WEBCAM_SMOOTHING.knob, Amount::get),
            moves: s.moves.map_or(WEBCAM_SMOOTHING.moves, Amount::get),
            move_filter: s.move_filter.unwrap_or_else(MoveFilter::webcam_default),
            move_amount: s.move_amount.map_or(WEBCAM_SMOOTHING.after_headlock, Amount::get),
            engine: s.engine.unwrap_or(WEBCAM_SMOOTHING.engine),
            headlock_label: headshot::smoothing::Engine::Headlock.label(),
            ask_camera: w.ask_camera.unwrap_or(true),
            auto_start: w.auto_start.unwrap_or(true),
            send_port: w.send_port.map(SendPort::get),
            camera_tilt: w.camera_tilt.unwrap_or(true),
            share: w.share.unwrap_or(false),
            response: Axes::from_fn(|axis| {
                let a = w.response.as_ref().and_then(|r| r.axis(axis));
                AxisResponseValues {
                    sensitivity: a.and_then(|a| a.sensitivity).map_or(1.0, Sensitivity::get),
                    sensitivity_set: a.is_some_and(|a| a.sensitivity.is_some()),
                    curve: Curve {
                        linked: a.and_then(|a| a.linked).unwrap_or(true),
                        pos: a.and_then(|a| a.pos.as_ref()).map_or_else(Points::default, CurveSide::points),
                        neg: a.and_then(|a| a.neg.as_ref()).map_or_else(Points::default, CurveSide::points),
                    },
                }
            }),
            set: WebcamSet {
                fov_deg: w.fov_deg.is_some(),
                smoothing: s.amount.is_some(),
                moves: s.moves.is_some(),
                move_filter: s.move_filter.is_some(),
                move_amount: s.move_amount.is_some(),
                engine: s.engine.is_some(),
                ask_camera: w.ask_camera.is_some(),
            },
        }
    }

    /// A game's mouse look tuning, with what the player set in it.
    pub fn mouse_look(&self, exe: &str) -> MouseLookValues {
        let t = self.mouse_look.as_ref().and_then(|m| m.get(exe)).cloned().unwrap_or_default();
        let d = Tuning::default();
        MouseLookValues {
            tuning: Tuning {
                counts_per_degree: t.counts_per_degree.map_or(d.counts_per_degree, CountsPerDegree::get),
                invert_yaw: t.invert_yaw.unwrap_or(d.invert_yaw),
                invert_pitch: t.invert_pitch.unwrap_or(d.invert_pitch),
                pause_on_cursor: t.pause_on_cursor.unwrap_or(d.pause_on_cursor),
            },
            set: MouseLookSet {
                counts_per_degree: t.counts_per_degree.is_some(),
                invert_yaw: t.invert_yaw.is_some(),
                invert_pitch: t.invert_pitch.is_some(),
                pause_on_cursor: t.pause_on_cursor.is_some(),
            },
        }
    }

    pub fn stereo(&self) -> Stereo {
        let (d, unset) = (Stereo::default(), StereoTable::default());
        let s = self.stereo.as_ref().unwrap_or(&unset);
        Stereo {
            enabled: s.enabled.unwrap_or(d.enabled),
            output: s.output.unwrap_or(d.output),
            depth: s.depth.map_or(d.depth, StereoDepth::get),
            pop_out: s.pop_out.map_or(d.pop_out, StereoPopOut::get),
            hud_depth: s.hud_depth.map_or(d.hud_depth, StereoHudDepth::get),
            swap_eyes: s.swap_eyes.unwrap_or(d.swap_eyes),
        }
    }

    pub fn vr(&self) -> Vr {
        let unset = VrTable::default();
        let v = self.vr.as_ref().unwrap_or(&unset);
        Vr {
            enabled: v.enabled.unwrap_or(false),
            mode: v.mode.unwrap_or_default(),
            headset_tracking: v.headset_tracking.unwrap_or(true),
            resolution: v.resolution.map_or(vr::DEFAULT_RESOLUTION, VrResolution::get),
            automatic_resolution: v.automatic_resolution.unwrap_or(true),
            turn_at: v.turn_at.map_or(vr::DEFAULT_TURN_AT, VrTurnAt::get),
            height: v.height.map_or(0, VrHeight::get),
        }
    }

    /// Whether the player has ever turned VR on.
    #[cfg_attr(not(windows), allow(dead_code, reason = "only the VR key asks, which is Windows only"))]
    pub fn vr_tried(&self) -> bool {
        self.vr.as_ref().is_some_and(|v| v.enabled.is_some())
    }

    /// The VR key's canonical text, `vr::DEFAULT_KEY` where the player set none.
    pub fn vr_key(&self) -> &str {
        self.vr.as_ref().and_then(|v| v.key.as_ref()).map_or(vr::DEFAULT_KEY, AppKey::get)
    }

    /// Which of the 3D settings with a Reset beside them the player set.
    fn stereo_set(&self) -> StereoSet {
        let unset = StereoTable::default();
        let s = self.stereo.as_ref().unwrap_or(&unset);
        StereoSet {
            output: s.output.is_some(),
            depth: s.depth.is_some(),
            pop_out: s.pop_out.is_some(),
            hud_depth: s.hud_depth.is_some(),
        }
    }

    /// Drops tables left with nothing set, so the writer puts no empty headers in the file.
    fn prune(&mut self) {
        if let Some(t) = &mut self.tracker {
            if t.smoothing.as_ref().is_some_and(|s| s.players.is_none() && s.amount.is_none()) {
                t.smoothing = None;
            }
            if *t == TrackerTable::default() {
                self.tracker = None;
            }
        }
        if let Some(w) = &mut self.webcam {
            if w.smoothing.as_ref().is_some_and(|s| *s == WebcamSmoothing::default()) {
                w.smoothing = None;
            }
            if let Some(r) = &mut w.response {
                let mut axes = r.axes_mut();
                for axis in &mut axes {
                    if axis.as_ref().is_some_and(|a| *a == WebcamAxisResponse::default()) {
                        **axis = None;
                    }
                }
                if axes.iter().all(|a| a.is_none()) {
                    w.response = None;
                }
            }
            if *w == WebcamTable::default() {
                self.webcam = None;
            }
        }
        if let Some(m) = &mut self.mouse_look {
            m.retain(|_, t| *t != MouseLookTable::default());
            if m.is_empty() {
                self.mouse_look = None;
            }
        }
        if self.stereo.as_ref().is_some_and(|s| *s == StereoTable::default()) {
            self.stereo = None;
        }
        if self.vr.as_ref().is_some_and(|v| *v == VrTable::default()) {
            self.vr = None;
        }
        if self.favourite_games.as_ref().is_some_and(|g| g.get().is_empty()) {
            self.favourite_games = None;
        }
        if self.quiet_games.as_ref().is_some_and(|g| g.get().is_empty()) {
            self.quiet_games = None;
        }
        if self.plugin_games.as_ref().is_some_and(|g| g.get().is_empty()) {
            self.plugin_games = None;
        }
        if self.prerelease_games.as_ref().is_some_and(|g| g.get().is_empty()) {
            self.prerelease_games = None;
        }
        if self.old_mods.as_ref().is_some_and(|t| t.keep.get().is_empty()) {
            self.old_mods = None;
        }
        if let Some(b) = &mut self.box_art {
            if b.offered.as_ref().is_some_and(|o| o.get().is_empty()) {
                b.offered = None;
            }
            if b.ask.is_none() && b.offered.is_none() {
                self.box_art = None;
            }
        }
    }

    fn text(&self) -> String {
        format!("{HEADER}{}", toml::to_string(self).expect("the settings serialize"))
    }
}

/// Why the file could not be read. Headstart opens to one screen that says so.
#[derive(Debug, Clone, PartialEq, Serialize, thiserror::Error)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum LoadError {
    #[error("HeadStart could not read {path}: {message}")]
    Unreadable { path: String, message: String },
    #[error("{path} was written by a newer version of HeadStart (settings version {version}; this one reads {VERSION})")]
    Newer { path: String, version: i64 },
}

/// Why a change was not made. The file and Headstart's copy are as they were.
#[derive(Debug, Clone, PartialEq, Serialize, thiserror::Error)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum ChangeError {
    #[error("settings.toml was changed outside HeadStart, so nothing was written")]
    Changed { path: String },
    #[error("{message}")]
    Refused { message: String },
    #[error("{message}")]
    Failed { message: String },
}

/// The file's text as Headstart reads it: the version first, then every key and value.
pub fn parse(text: &str, path: &Path) -> Result<File, LoadError> {
    let unreadable = |message: String| LoadError::Unreadable { path: path.display().to_string(), message };
    let table: toml::Table = text.parse().map_err(|e: toml::de::Error| unreadable(e.to_string()))?;
    match table.get("version") {
        None => return Err(unreadable("it has no version line, so HeadStart cannot tell which HeadStart wrote it".into())),
        Some(toml::Value::Integer(v)) if *v > VERSION => return Err(LoadError::Newer { path: path.display().to_string(), version: *v }),
        // Version 3 added one_game_list, version 4 the webcam's auto_start, version 5
        // close_to_tray and told_about_tray, version 6 update_automatically, version 7
        // newest_first, version 8 favourite_games, version 9 the webcam's camera_tilt,
        // version 10 language, version 11 the webcam's move_filter and move_amount, version
        // 12 quiet_games, version 13 told_about_minimize, version 14 the name headlock for the webcam
        // engine hold, which is still read, version 15 test_updates, version 16 the webcam's share, version 17 firewall_warning,
        // version 18 the webcam's response, version 19 the tracker's response, version 20
        // plugin_games, version 21 prerelease_games, version 22 stereo, version 23 vr, which took the
        // headset out of stereo, and version 24 the size VR is drawn at. A version 2 to 21 file reads as it stands,
        // and so does a version 23 one.
        Some(toml::Value::Integer(22)) => {
            if let Some(apart) = with_v22_headset_in_vr(table) {
                return apart.try_into().map_err(|e: toml::de::Error| unreadable(e.to_string()));
            }
        }
        Some(toml::Value::Integer(v)) if (2..=VERSION).contains(v) => {}
        Some(toml::Value::Integer(1)) => {
            if let Some(without) = without_v1_webcam_tracker(table).map_err(unreadable)? {
                return without.try_into().map_err(|e: toml::de::Error| unreadable(e.to_string()));
            }
        }
        Some(v) => return Err(unreadable(format!("its version is {v}; this HeadStart reads versions 1 to {VERSION}"))),
    }
    toml::from_str(text).map_err(|e: toml::de::Error| unreadable(e.to_string()))
}

/// A version 1 file may name one of two webcam trackers in `[webcam] tracker`, which is all
/// that sets it apart from version 2. Returns the file without that key, or None when it has
/// none and reads as it stands.
fn without_v1_webcam_tracker(mut file: toml::Table) -> Result<Option<toml::Table>, String> {
    let Some(toml::Value::Table(webcam)) = file.get_mut("webcam") else { return Ok(None) };
    match webcam.remove("tracker") {
        None => Ok(None),
        Some(toml::Value::String(name)) if name == "headshot" || name == "mediapipe" => Ok(Some(file)),
        Some(other) => Err(format!("[webcam] tracker is {other}; in a version 1 file it is \"headshot\" or \"mediapipe\"")),
    }
}

/// A version 22 file has the VR headset in `[stereo]`, among the displays in `output`. Returns the
/// file with it in `[vr]`, or None when it has none and reads as it stands.
fn with_v22_headset_in_vr(mut file: toml::Table) -> Option<toml::Table> {
    let stereo = file.get_mut("stereo")?.as_table_mut()?;
    let mut vr = toml::Table::new();
    let mode = match stereo.get("output").and_then(toml::Value::as_str) {
        Some("openxr") => Some("inside"),
        Some("steamvr") => Some("screen"),
        _ => None,
    };
    if let Some(mode) = mode {
        stereo.remove("output");
        vr.insert("mode".into(), mode.into());
        vr.extend(stereo.remove_entry("enabled"));
    }
    vr.extend(stereo.remove_entry("headset_tracking"));
    if vr.is_empty() {
        return None;
    }
    file.insert("vr".into(), vr.into());
    Some(file)
}

/// The settings Headstart runs on, with the bytes last read from or written to the file.
#[derive(Debug)]
pub struct Store {
    path: PathBuf,
    file: File,
    /// `None` when there is no file.
    bytes: Option<Vec<u8>>,
    /// Why the games do not have these 3D settings, until they do (`crate::stereo`).
    stereo_unwritten: Option<String>,
}

fn read_bytes(path: &Path) -> Result<Option<Vec<u8>>, String> {
    match std::fs::read(path) {
        Ok(b) => Ok(Some(b)),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e.to_string()),
    }
}

impl Store {
    /// Loads `path`, or with no file there and an earlier Headstart's settings.json at `legacy`,
    /// writes the choices carried over from it to `path` first. The old file is left as it was.
    pub fn load_carrying(path: PathBuf, legacy: &Path) -> Result<Store, LoadError> {
        let unreadable = |path: &Path, message: String| LoadError::Unreadable { path: path.display().to_string(), message };
        if read_bytes(&path).map_err(|m| unreadable(&path, m))?.is_some() {
            return Store::load(path);
        }
        let Some(old) = read_bytes(legacy).map_err(|m| unreadable(legacy, m))? else { return Store::load(path) };
        let text = String::from_utf8(old).map_err(|e| unreadable(legacy, format!("it is not UTF-8 text ({e})")))?;
        let file = carry_over(&text).map_err(|m| unreadable(legacy, m))?;
        if file == (File { version: VERSION, ..File::default() }) {
            return Store::load(path);
        }
        let mut store = Store { path, file: File { version: VERSION, ..File::default() }, bytes: None, stereo_unwritten: None };
        let text = file.text();
        store.write(&text).map_err(|m| unreadable(&store.path, m))?;
        store.file = file;
        store.bytes = Some(text.into_bytes());
        Ok(store)
    }

    pub fn load(path: PathBuf) -> Result<Store, LoadError> {
        let bytes = read_bytes(&path).map_err(|message| LoadError::Unreadable { path: path.display().to_string(), message })?;
        let file = match &bytes {
            None => File { version: VERSION, ..File::default() },
            Some(b) => {
                let text = std::str::from_utf8(b).map_err(|e| LoadError::Unreadable {
                    path: path.display().to_string(),
                    message: format!("it is not UTF-8 text ({e})"),
                })?;
                parse(text, &path)?
            }
        };
        Ok(Store { path, file, bytes, stereo_unwritten: None })
    }

    pub fn file(&self) -> &File {
        &self.file
    }

    fn stereo_path(&self) -> PathBuf {
        stereo::file_in(self.path.parent().expect("settings.toml is in a folder"))
    }

    /// VR is on Windows only, and a settings.toml brought to Linux may still have it on.
    fn tell_games(&self, file: &File) -> Result<(), String> {
        stereo::put(&self.stereo_path(), &file.stereo(), cfg!(windows) && file.vr().enabled)
    }

    /// Has the games' file of the 3D settings hold these. Why it could not shows in the view.
    pub fn write_stereo(&mut self) -> Result<(), String> {
        let put = self.tell_games(&self.file);
        self.stereo_unwritten = put.as_ref().err().cloned();
        put
    }

    /// Applies one edit and writes the file, after the games' file of the 3D settings where the
    /// edit is to one of those. On any error the files on disk and this copy are left as they were.
    pub fn change(&mut self, edit: &Edit) -> Result<(), ChangeError> {
        let failed = |message: String| ChangeError::Failed { message };
        let now = read_bytes(&self.path).map_err(|e| failed(format!("HeadStart could not read {}: {e}", self.path.display())))?;
        if now != self.bytes {
            return Err(ChangeError::Changed { path: self.path.display().to_string() });
        }
        let mut file = self.file.clone();
        file.version = VERSION;
        file.apply(edit).map_err(|message| ChangeError::Refused { message })?;
        let text = file.text();
        let reread = parse(&text, &self.path).map_err(|e| failed(format!("HeadStart wrote settings it could not read back: {e}")))?;
        assert_eq!(reread, file, "settings.toml reads back as written");
        if edit.touches_stereo() {
            self.tell_games(&file).map_err(failed)?;
        }
        // `now` was the file a moment ago, so with the same text there is nothing to write.
        if self.bytes.as_deref() != Some(text.as_bytes()) {
            if let Err(e) = self.write(&text) {
                let back = if edit.touches_stereo() { self.tell_games(&self.file) } else { Ok(()) };
                return Err(failed(match back {
                    Ok(()) => e,
                    Err(back) => format!("{e}; and {back}"),
                }));
            }
        }
        if edit.touches_stereo() {
            self.stereo_unwritten = None;
        }
        self.file = file;
        self.bytes = Some(text.into_bytes());
        Ok(())
    }

    fn write(&self, text: &str) -> Result<(), String> {
        write_toml(&self.path, text)
    }
}

/// Writes `text` to `<path>.tmp` beside the TOML file at `path` and renames it over the file,
/// so a write that fails leaves the file as it was. Makes the folder first.
pub fn write_toml(path: &Path, text: &str) -> Result<(), String> {
    let dir = path.parent().expect("HeadStart's TOML files sit in a folder");
    std::fs::create_dir_all(dir).map_err(|e| format!("HeadStart could not make {}: {e}", dir.display()))?;
    let tmp = path.with_extension("toml.tmp");
    let write = || -> std::io::Result<()> {
        let mut f = std::fs::File::create(&tmp)?;
        f.write_all(text.as_bytes())?;
        f.sync_all()
    };
    write().map_err(|e| format!("HeadStart could not write {}: {e}", tmp.display()))?;
    std::fs::rename(&tmp, path).map_err(|e| format!("HeadStart could not replace {} with {}: {e}", path.display(), tmp.display()))
}

/// Moves the file that could not be read aside as `<its name>.unreadable-<stamp>`, so Headstart
/// starts with its defaults. Refused for a newer Headstart's file, which that Headstart still needs.
pub fn move_aside(problem: &LoadError, stamp: &str) -> Result<PathBuf, String> {
    let path = match problem {
        LoadError::Newer { .. } => {
            return Err("A newer HeadStart's settings are not moved aside; install that version, or move the file yourself".into())
        }
        LoadError::Unreadable { path, .. } => Path::new(path),
    };
    let name = path.file_name().ok_or_else(|| format!("{} names no file", path.display()))?.to_string_lossy();
    let aside = path.with_file_name(format!("{name}.unreadable-{stamp}"));
    std::fs::rename(path, &aside).map_err(|e| format!("HeadStart could not rename {} to {}: {e}", path.display(), aside.display()))?;
    Ok(aside)
}

