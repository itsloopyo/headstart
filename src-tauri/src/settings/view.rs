// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the page shows of the settings, every value with its default filled in.

use headshot::smoothing::Engine;
use headstart_core::freelook::Tuning;
use headshot::camera_fov::ListedFov;
use headshot::response::Curve;
use headstart_webcam::response::Axes;
use headstart_webcam::session::MoveFilter;
use serde::Serialize;

use super::Store;
use crate::boxart::ArtId;
use crate::language;
use crate::stereo::Stereo;
use crate::vr::Vr;

/// What the page shows of Headstart's settings, every value with its default filled in.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct View {
    /// The language the window is shown in.
    pub language: String,
    /// Whether the player picked it, rather than Headstart following the system.
    pub language_set: bool,
    pub system_language: String,
    pub auto_mode: bool,
    /// Canonical text, empty for no key.
    pub recenter_key: String,
    pub recenter_key_set: bool,
    /// Whether the Games page lists every game together rather than grouped by installed and not.
    pub one_game_list: bool,
    /// Whether the Games page lists the games Headstart listed most recently first, rather than by name.
    pub newest_first: bool,
    /// The games the Games page lists before the others, by game key.
    pub favourite_games: Vec<String>,
    /// The games whose message in front of the game, when Auto head tracking leaves them alone, the
    /// player turned off, by game key.
    pub quiet_games: Vec<String>,
    /// Whether the window's close button keeps Headstart running in the tray.
    pub close_to_tray: bool,
    /// Whether Headstart downloads its own newer version and installs it at its next start.
    pub update_automatically: bool,
    /// Whether Headstart updates to a pre-release too.
    pub test_updates: bool,
    /// Whether every page warns that Windows Firewall may block a tracker.
    pub firewall_warning: bool,
    pub tracker_port: u16,
    pub tracker_port_set: bool,
    pub tracker_smoothing: TrackerSmoothingValues,
    /// Whether the webcam's response shapes other trackers' poses too.
    pub tracker_response: bool,
    pub webcam: WebcamValues,
    /// The games whose old standalone mod the player keeps beside Headstart, by game key.
    pub kept_old_mods: Vec<String>,
    pub box_art: BoxArtValues,
    pub stereo: StereoValues,
    pub vr: VrValues,
    pub path: String,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct VrValues {
    #[serde(flatten)]
    pub values: Vr,
    /// The key that jumps between VR and flat, as canonical text; empty for no key.
    pub key: String,
    pub set: VrSet,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct VrSet {
    pub mode: bool,
    pub key: bool,
    pub resolution: bool,
    pub turn_at: bool,
    pub height: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct StereoValues {
    #[serde(flatten)]
    pub values: Stereo,
    pub set: StereoSet,
    /// Why the games do not have these settings, or whether VR is on, or None once they do.
    pub unwritten: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct StereoSet {
    pub output: bool,
    pub depth: bool,
    pub pop_out: bool,
    pub hud_depth: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct BoxArtValues {
    /// Whether the Games page offers to download missing box art.
    pub ask: bool,
    pub ask_set: bool,
    /// The games already offered, by art id, in order.
    pub offered: Vec<ArtId>,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct TrackerSmoothingValues {
    /// Players whose tracker each game's backend smooths, in order.
    pub players: Vec<u8>,
    /// The amount, 0 lightest to 1 heaviest.
    pub amount: f64,
    pub set: TrackerSmoothingSet,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct TrackerSmoothingSet {
    pub players: bool,
    pub amount: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct WebcamValues {
    pub camera: Option<String>,
    /// The field of view the player set, or else the camera's listed one, or else headshot's
    /// default. A running session may have measured another (its `fov_deg`).
    pub fov_deg: f64,
    /// The camera's listed field of view, if it is one Headstart knows.
    pub fov_listed: Option<ListedFov>,
    /// The amount, 0 lightest to 1 heaviest.
    pub smoothing: f64,
    /// How firmly Headlock holds an axis the head is not moving while it moves another, 0 not at
    /// all to 1 most.
    pub moves: f64,
    /// The filter that smooths a moving head after Headlock, and its amount.
    pub move_filter: MoveFilter,
    pub move_amount: f64,
    pub engine: Engine,
    /// The runtime's name for Headlock, which the page shows.
    pub headlock_label: &'static str,
    pub ask_camera: bool,
    /// Whether Auto webcam starts the webcam by itself.
    pub auto_start: bool,
    /// Where the webcam's poses go instead of Headstart's tracker port, if anywhere.
    pub send_port: Option<u16>,
    /// Whether the camera's tilt is measured and the centre levelled by it.
    pub camera_tilt: bool,
    /// Whether other apps can pick the running webcam's picture as HeadStart Camera.
    pub share: bool,
    /// How far each axis of the webcam's pose goes for how far the head went.
    pub response: Axes<AxisResponseValues>,
    pub set: WebcamSet,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct AxisResponseValues {
    pub sensitivity: f64,
    pub sensitivity_set: bool,
    pub curve: Curve,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct WebcamSet {
    pub fov_deg: bool,
    pub smoothing: bool,
    pub moves: bool,
    pub move_filter: bool,
    pub move_amount: bool,
    pub engine: bool,
    pub ask_camera: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct MouseLookValues {
    pub tuning: Tuning,
    pub set: MouseLookSet,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct MouseLookSet {
    pub counts_per_degree: bool,
    pub invert_yaw: bool,
    pub invert_pitch: bool,
    pub pause_on_cursor: bool,
}

impl Store {
    pub fn view(&self) -> View {
        let f = &self.file;
        View {
            language: language::code(f.language()),
            language_set: f.language().is_some(),
            system_language: language::code(None),
            auto_mode: f.auto_on(),
            recenter_key: f.recenter_key().to_string(),
            recenter_key_set: f.recenter_key.is_some(),
            one_game_list: f.one_game_list == Some(true),
            newest_first: f.newest_first == Some(true),
            favourite_games: f.favourite_games.as_ref().map_or_else(Vec::new, |g| g.get().iter().map(|k| k.get().to_string()).collect()),
            quiet_games: f.quiet_games.as_ref().map_or_else(Vec::new, |g| g.get().iter().map(|k| k.get().to_string()).collect()),
            close_to_tray: f.close_to_tray(),
            update_automatically: f.update_automatically(),
            test_updates: f.test_updates(),
            firewall_warning: f.firewall_warning(),
            tracker_port: f.tracker_port(),
            tracker_port_set: f.tracker.as_ref().is_some_and(|t| t.port.is_some()),
            tracker_smoothing: f.tracker_smoothing(),
            tracker_response: f.tracker_response(),
            webcam: f.webcam(),
            kept_old_mods: f.old_mods.as_ref().map_or_else(Vec::new, |t| t.keep.get().iter().map(|k| k.get().to_string()).collect()),
            box_art: BoxArtValues {
                ask: f.box_art.as_ref().and_then(|b| b.ask).unwrap_or(true),
                ask_set: f.box_art.as_ref().is_some_and(|b| b.ask.is_some()),
                offered: f.box_art.as_ref().and_then(|b| b.offered.as_ref()).map_or_else(Vec::new, |o| o.get().to_vec()),
            },
            stereo: StereoValues { values: f.stereo(), set: f.stereo_set(), unwritten: self.stereo_unwritten.clone() },
            vr: VrValues {
                values: Vr { mode: if cfg!(windows) { f.vr().mode } else { crate::vr::Mode::Inside }, ..f.vr() },
                key: f.vr_key().to_string(),
                set: VrSet {
                    mode: f.vr.as_ref().is_some_and(|v| v.mode.is_some()),
                    key: f.vr.as_ref().is_some_and(|v| v.key.is_some()),
                    resolution: f.vr.as_ref().is_some_and(|v| v.resolution.is_some()),
                    turn_at: f.vr.as_ref().is_some_and(|v| v.turn_at.is_some()),
                    height: f.vr.as_ref().is_some_and(|v| v.height.is_some()),
                },
            },
            path: self.path.display().to_string(),
        }
    }
}
