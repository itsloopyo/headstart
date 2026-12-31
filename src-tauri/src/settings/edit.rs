// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The changes the page makes to the settings, one setting at a time, and how each lands in the
//! file.

use headshot::smoothing::Engine;
use headshot::response::Curve;
use headstart_webcam::response::Axis;
use headstart_webcam::session::MoveFilter;
use serde::Deserialize;

use super::checked::{Amount, AppKey, CountsPerDegree, CurveSide, Fov, GameKey, LanguageCode, Players, Port, SendPort, Sensitivity};
use super::checked::{StereoDepth, StereoHudDepth, StereoPopOut, VrHeight, VrResolution, VrTurnAt};
use super::{StereoTable, VrTable};
use super::{BoxArtTable, File, MouseLookTable, TrackerSmoothing, TrackerTable, WebcamAxisResponse, WebcamSmoothing, WebcamTable};
use crate::boxart::RawArtId;
use crate::stereo::Output;
use crate::vr::Mode;

/// One change to one setting, as the page sends it.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "kind", rename_all = "camelCase")]
pub enum Edit {
    Set { setting: Setting },
    /// Removes the setting from the file, so it takes its default. Auto head tracking has none: its
    /// only default is "not asked".
    Reset { key: Key },
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "key", content = "value", rename_all = "snake_case")]
pub enum Setting {
    AutoMode(bool),
    /// A language's code in locales/languages.json.
    Language(String),
    /// The in-game keys' list syntax, by name; empty for no key.
    RecenterKey(String),
    OneGameList(bool),
    NewestFirst(bool),
    /// Lists this game before the others on the Games page, by the catalog's game key.
    FavouriteGame(String),
    /// Turns off a message in front of a game, by its key in `quiet_games`.
    QuietGame(String),
    /// Has Play put HeadStart's plugin in this game, by the catalog's game key.
    PluginGame(String),
    /// Has this game's package take its pre-releases too, by the catalog's game key.
    PrereleaseGame(String),
    CloseToTray(bool),
    UpdateAutomatically(bool),
    TestUpdates(bool),
    FirewallWarning(bool),
    /// Set by Headstart once it has said it is still in the tray.
    ToldAboutTray(bool),
    /// Set by Headstart once it has said it is still running, minimized, where there is no tray.
    ToldAboutMinimize(bool),
    TrackerPort(i64),
    /// Turns smoothing on or off for one player's tracker.
    TrackerSmoothingPlayer { player: i64, on: bool },
    TrackerSmoothingAmount(f64),
    /// Whether the webcam's response shapes other trackers' poses too.
    TrackerResponse(bool),
    WebcamCamera(String),
    WebcamFov(f64),
    WebcamSmoothingEngine(Engine),
    WebcamSmoothingAmount(f64),
    WebcamSmoothingMoves(f64),
    WebcamSmoothingMoveFilter(MoveFilter),
    WebcamSmoothingMoveAmount(f64),
    /// Whether the window asks the player to choose a webcam when a camera is plugged in and none was chosen, or the chosen one is not plugged in.
    WebcamAskCamera(bool),
    /// Whether the webcam starts by itself while a game Headstart turned on runs.
    WebcamAutoStart(bool),
    /// Sends the webcam's poses to this port on this PC instead of Headstart's tracker port.
    WebcamSendPort(i64),
    /// Whether the camera's tilt is measured as the webcam starts and the centre levelled by it.
    WebcamCameraTilt(bool),
    WebcamShare(bool),
    /// What one axis of the webcam's pose is multiplied by after its curve.
    WebcamResponseSensitivity { axis: Axis, value: f64 },
    /// One axis's curve, whole, as headshot-runtime's rules left it (`crate::response`).
    WebcamResponseCurve { axis: Axis, curve: Curve },
    /// The curves of all six axes at once, in `Axis::ALL`'s order, as one of headshot-runtime's
    /// presets gives them. The sensitivities stay.
    WebcamResponseCurves([Curve; 6]),
    MouseLook { exe: String, field: MouseLookField },
    /// Whether games are drawn in 3D.
    StereoEnabled(bool),
    StereoOutput(Output),
    StereoDepth(f64),
    StereoPopOut(f64),
    StereoHudDepth(f64),
    StereoSwapEyes(bool),
    /// Whether games are shown in a VR headset. Off is kept as such, as `vr::watch` goes by whether
    /// it was ever on.
    VrEnabled(bool),
    VrMode(Mode),
    VrKey(String),
    VrHeadsetTracking(bool),
    VrResolution(i64),
    VrAutomaticResolution(bool),
    VrTurnAt(i64),
    VrHeight(i64),
    /// Keeps this game's old standalone head tracking mod beside Headstart, by the catalog's
    /// game key.
    KeepOldMod(String),
    /// Whether the Games page offers to download missing box art.
    BoxArtAsk(bool),
    /// Adds games, by art id, to those the page has offered box art for.
    BoxArtOffered(Vec<RawArtId>),
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "key", content = "value", rename_all = "snake_case")]
pub enum MouseLookField {
    CountsPerDegree(f64),
    InvertYaw(bool),
    InvertPitch(bool),
    PauseOnCursor(bool),
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "key", rename_all = "snake_case")]
#[allow(clippy::enum_variant_names, reason = "RecenterKey is the recenter_key setting's name")]
pub enum Key {
    /// Follows the system's language.
    Language,
    RecenterKey,
    OneGameList,
    NewestFirst,
    /// Lists this game among the others again.
    FavouriteGame { game: String },
    /// Shows a message in front of a game again, by its key in `quiet_games`.
    QuietGame { game: String },
    /// Keeps HeadStart's plugin out of this game again.
    PluginGame { game: String },
    /// Keeps this game's package to its releases again.
    PrereleaseGame { game: String },
    CloseToTray,
    UpdateAutomatically,
    TestUpdates,
    FirewallWarning,
    TrackerPort,
    TrackerSmoothingPlayers,
    TrackerSmoothingAmount,
    TrackerResponse,
    WebcamFov,
    WebcamSmoothingEngine,
    WebcamSmoothingAmount,
    WebcamSmoothingMoves,
    WebcamSmoothingMoveFilter,
    WebcamSmoothingMoveAmount,
    WebcamAskCamera,
    WebcamAutoStart,
    WebcamSendPort,
    WebcamCameraTilt,
    WebcamShare,
    WebcamResponseSensitivity { axis: Axis },
    /// One axis goes out as tracked again: no curve, and a sensitivity of 1.
    WebcamResponse { axis: Axis },
    /// Every axis goes out as tracked again.
    WebcamResponseAll,
    MouseLook { exe: String, field: MouseLookKey },
    StereoEnabled,
    StereoOutput,
    StereoDepth,
    StereoPopOut,
    StereoHudDepth,
    StereoSwapEyes,
    VrMode,
    VrKey,
    VrHeadsetTracking,
    VrResolution,
    VrAutomaticResolution,
    VrTurnAt,
    VrHeight,
    /// Offers again to uninstall this game's old standalone mod.
    KeepOldMod { game: String },
    BoxArtAsk,
    /// Forgets which games were offered box art, so the page asks about every one again.
    BoxArtOffered,
}

#[derive(Debug, Clone, Copy, PartialEq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum MouseLookKey {
    CountsPerDegree,
    InvertYaw,
    InvertPitch,
    PauseOnCursor,
}

impl Edit {
    pub fn touches_tracker_port(&self) -> bool {
        matches!(self, Edit::Set { setting: Setting::TrackerPort(_) } | Edit::Reset { key: Key::TrackerPort })
    }

    /// Where the webcam's poses go, which a running session takes by starting again.
    pub fn touches_webcam_send_port(&self) -> bool {
        matches!(self, Edit::Set { setting: Setting::WebcamSendPort(_) } | Edit::Reset { key: Key::WebcamSendPort })
    }

    /// Which players a game's backend smooths, or how much: written into every game Headstart has on.
    pub fn touches_tracker_smoothing(&self) -> bool {
        matches!(
            self,
            Edit::Set { setting: Setting::TrackerSmoothingPlayer { .. } | Setting::TrackerSmoothingAmount(_) }
                | Edit::Reset { key: Key::TrackerSmoothingPlayers | Key::TrackerSmoothingAmount }
        )
    }

    /// The 3D settings every game reads from a file of their own (`crate::stereo`), and whether VR is on.
    pub fn touches_stereo(&self) -> bool {
        matches!(
            self,
            Edit::Set {
                setting: Setting::StereoEnabled(_)
                    | Setting::StereoOutput(_)
                    | Setting::StereoDepth(_)
                    | Setting::StereoPopOut(_)
                    | Setting::StereoHudDepth(_)
                    | Setting::StereoSwapEyes(_)
                    | Setting::VrEnabled(_)
            } | Edit::Reset {
                key: Key::StereoEnabled | Key::StereoOutput | Key::StereoDepth | Key::StereoPopOut | Key::StereoHudDepth | Key::StereoSwapEyes
            }
        )
    }

    /// The field of view, the smoothing, the camera tilt, the sharing or the response, which a running webcam session takes as they change,
    /// and whether the response shapes other trackers' poses, which the tracker port takes.
    pub fn touches_webcam_tuning(&self) -> bool {
        matches!(
            self,
            Edit::Set {
                setting: Setting::WebcamFov(_)
                    | Setting::WebcamSmoothingEngine(_)
                    | Setting::WebcamSmoothingAmount(_)
                    | Setting::WebcamSmoothingMoves(_)
                    | Setting::WebcamSmoothingMoveFilter(_)
                    | Setting::WebcamSmoothingMoveAmount(_)
                    | Setting::WebcamCameraTilt(_)
                    | Setting::WebcamShare(_)
                    | Setting::WebcamResponseSensitivity { .. }
                    | Setting::WebcamResponseCurve { .. }
                    | Setting::WebcamResponseCurves(_)
                    | Setting::TrackerResponse(_)
            } | Edit::Reset {
                key: Key::WebcamFov
                    | Key::WebcamSmoothingEngine
                    | Key::WebcamSmoothingAmount
                    | Key::WebcamSmoothingMoves
                    | Key::WebcamSmoothingMoveFilter
                    | Key::WebcamSmoothingMoveAmount
                    | Key::WebcamCameraTilt
                    | Key::WebcamShare
                    | Key::WebcamResponseSensitivity { .. }
                    | Key::WebcamResponse { .. }
                    | Key::WebcamResponseAll
                    | Key::TrackerResponse
            }
        )
    }
}

impl File {
    pub(super) fn apply(&mut self, edit: &Edit) -> Result<(), String> {
        match edit {
            Edit::Set { setting } => self.set(setting)?,
            Edit::Reset { key } => self.reset(key)?,
        }
        self.prune();
        Ok(())
    }

    fn set(&mut self, setting: &Setting) -> Result<(), String> {
        match setting {
            Setting::AutoMode(on) => self.auto_mode = Some(*on),
            Setting::Language(code) => self.language = Some(LanguageCode::new(code)?),
            Setting::RecenterKey(text) => self.recenter_key = Some(AppKey::new(text)?),
            Setting::OneGameList(on) => self.one_game_list = Some(*on),
            Setting::NewestFirst(on) => self.newest_first = Some(*on),
            Setting::FavouriteGame(game) => {
                self.favourite_games = Some(self.favourite_games.clone().unwrap_or_default().with(GameKey::new(game)?)?);
            }
            Setting::QuietGame(game) => {
                self.quiet_games = Some(self.quiet_games.clone().unwrap_or_default().with(GameKey::new(game)?)?);
            }
            Setting::PluginGame(game) => {
                self.plugin_games = Some(self.plugin_games.clone().unwrap_or_default().with(GameKey::new(game)?)?);
            }
            Setting::PrereleaseGame(game) => {
                self.prerelease_games = Some(self.prerelease_games.clone().unwrap_or_default().with(GameKey::new(game)?)?);
            }
            Setting::CloseToTray(on) => self.close_to_tray = Some(*on),
            Setting::UpdateAutomatically(on) => self.update_automatically = Some(*on),
            Setting::TestUpdates(on) => self.test_updates = Some(*on),
            Setting::FirewallWarning(on) => self.firewall_warning = Some(*on),
            Setting::ToldAboutTray(told) => self.told_about_tray = Some(*told),
            Setting::ToldAboutMinimize(told) => self.told_about_minimize = Some(*told),
            Setting::TrackerPort(port) => self.tracker_mut().port = Some(Port::new(*port)?),
            Setting::TrackerSmoothingPlayer { player, on } => {
                let s = self.tracker_smoothing_mut();
                let mut list: Vec<i64> = s.players.as_ref().map_or_else(Vec::new, |p| p.get().iter().map(|&n| i64::from(n)).collect());
                list.retain(|&n| n != *player);
                if *on {
                    list.push(*player);
                }
                s.players = Some(Players::new(list)?);
            }
            Setting::TrackerSmoothingAmount(amount) => self.tracker_smoothing_mut().amount = Some(Amount::new(*amount)?),
            Setting::TrackerResponse(on) => self.tracker_mut().response = Some(*on),
            Setting::WebcamCamera(camera) => self.webcam_mut().camera = Some(camera.clone()),
            Setting::WebcamFov(fov) => self.webcam_mut().fov_deg = Some(Fov::new(*fov)?),
            Setting::WebcamSmoothingEngine(engine) => self.webcam_smoothing_mut().engine = Some(*engine),
            Setting::WebcamSmoothingAmount(amount) => self.webcam_smoothing_mut().amount = Some(Amount::new(*amount)?),
            Setting::WebcamSmoothingMoves(moves) => self.webcam_smoothing_mut().moves = Some(Amount::new(*moves)?),
            Setting::WebcamSmoothingMoveFilter(filter) => self.webcam_smoothing_mut().move_filter = Some(*filter),
            Setting::WebcamSmoothingMoveAmount(amount) => self.webcam_smoothing_mut().move_amount = Some(Amount::new(*amount)?),
            Setting::WebcamAskCamera(on) => self.webcam_mut().ask_camera = Some(*on),
            Setting::WebcamAutoStart(on) => self.webcam_mut().auto_start = Some(*on),
            Setting::WebcamSendPort(port) => self.webcam_mut().send_port = Some(SendPort::new(*port)?),
            Setting::WebcamCameraTilt(on) => self.webcam_mut().camera_tilt = Some(*on),
            Setting::WebcamShare(on) => self.webcam_mut().share = Some(*on),
            Setting::WebcamResponseSensitivity { axis, value } => self.webcam_response_mut(*axis).sensitivity = Some(Sensitivity::new(*value)?),
            Setting::WebcamResponseCurve { axis, curve } => self.set_webcam_curve(*axis, curve),
            Setting::WebcamResponseCurves(curves) => Axis::ALL.iter().zip(curves).for_each(|(axis, curve)| self.set_webcam_curve(*axis, curve)),
            Setting::KeepOldMod(game) => {
                let table = self.old_mods.get_or_insert_with(Default::default);
                table.keep = table.keep.with(GameKey::new(game)?)?;
            }
            Setting::BoxArtAsk(on) => self.box_art_mut().ask = Some(*on),
            Setting::BoxArtOffered(ids) => {
                let table = self.box_art_mut();
                table.offered = Some(table.offered.clone().unwrap_or_default().with(ids)?);
            }
            Setting::MouseLook { exe, field } => {
                let t = self.mouse_look_mut(exe);
                match field {
                    MouseLookField::CountsPerDegree(v) => t.counts_per_degree = Some(CountsPerDegree::new(*v)?),
                    MouseLookField::InvertYaw(v) => t.invert_yaw = Some(*v),
                    MouseLookField::InvertPitch(v) => t.invert_pitch = Some(*v),
                    MouseLookField::PauseOnCursor(v) => t.pause_on_cursor = Some(*v),
                }
            }
            Setting::StereoEnabled(on) => self.stereo_mut().enabled = Some(*on),
            Setting::StereoOutput(output) => self.stereo_mut().output = Some(*output),
            Setting::StereoDepth(depth) => self.stereo_mut().depth = Some(StereoDepth::new(*depth)?),
            Setting::StereoPopOut(pop_out) => self.stereo_mut().pop_out = Some(StereoPopOut::new(*pop_out)?),
            Setting::StereoHudDepth(depth) => self.stereo_mut().hud_depth = Some(StereoHudDepth::new(*depth)?),
            Setting::StereoSwapEyes(on) => self.stereo_mut().swap_eyes = Some(*on),
            Setting::VrEnabled(on) => self.vr_mut().enabled = Some(*on),
            Setting::VrMode(mode) => self.vr_mut().mode = Some(*mode),
            Setting::VrKey(text) => self.vr_mut().key = Some(AppKey::new(text)?),
            Setting::VrHeadsetTracking(on) => self.vr_mut().headset_tracking = Some(*on),
            Setting::VrResolution(percent) => self.vr_mut().resolution = Some(VrResolution::new(*percent)?),
            Setting::VrAutomaticResolution(on) => self.vr_mut().automatic_resolution = Some(*on),
            Setting::VrTurnAt(degrees) => self.vr_mut().turn_at = Some(VrTurnAt::new(*degrees)?),
            Setting::VrHeight(cm) => self.vr_mut().height = Some(VrHeight::new(*cm)?),
        }
        Ok(())
    }

    /// Clears the value `key` names. A table this opens empty is dropped again by `prune`,
    /// which `apply` runs after every edit.
    fn reset(&mut self, key: &Key) -> Result<(), String> {
        match key {
            Key::Language => self.language = None,
            Key::RecenterKey => self.recenter_key = None,
            Key::OneGameList => self.one_game_list = None,
            Key::NewestFirst => self.newest_first = None,
            Key::FavouriteGame { game } => {
                let key = GameKey::new(game)?;
                self.favourite_games = self.favourite_games.as_ref().map(|g| g.without(&key));
            }
            Key::QuietGame { game } => {
                let key = GameKey::new(game)?;
                self.quiet_games = self.quiet_games.as_ref().map(|g| g.without(&key));
            }
            Key::PluginGame { game } => {
                let key = GameKey::new(game)?;
                self.plugin_games = self.plugin_games.as_ref().map(|g| g.without(&key));
            }
            Key::PrereleaseGame { game } => {
                let key = GameKey::new(game)?;
                self.prerelease_games = self.prerelease_games.as_ref().map(|g| g.without(&key));
            }
            Key::CloseToTray => self.close_to_tray = None,
            Key::UpdateAutomatically => self.update_automatically = None,
            Key::TestUpdates => self.test_updates = None,
            Key::FirewallWarning => self.firewall_warning = None,
            Key::TrackerPort => self.tracker_mut().port = None,
            Key::TrackerSmoothingPlayers => self.tracker_smoothing_mut().players = None,
            Key::TrackerSmoothingAmount => self.tracker_smoothing_mut().amount = None,
            Key::TrackerResponse => self.tracker_mut().response = None,
            Key::WebcamFov => self.webcam_mut().fov_deg = None,
            Key::WebcamSmoothingEngine => self.webcam_smoothing_mut().engine = None,
            Key::WebcamSmoothingAmount => self.webcam_smoothing_mut().amount = None,
            Key::WebcamSmoothingMoves => self.webcam_smoothing_mut().moves = None,
            Key::WebcamSmoothingMoveFilter => self.webcam_smoothing_mut().move_filter = None,
            Key::WebcamSmoothingMoveAmount => self.webcam_smoothing_mut().move_amount = None,
            Key::WebcamAskCamera => self.webcam_mut().ask_camera = None,
            Key::WebcamAutoStart => self.webcam_mut().auto_start = None,
            Key::WebcamSendPort => self.webcam_mut().send_port = None,
            Key::WebcamCameraTilt => self.webcam_mut().camera_tilt = None,
            Key::WebcamShare => self.webcam_mut().share = None,
            Key::WebcamResponseSensitivity { axis } => self.webcam_response_mut(*axis).sensitivity = None,
            Key::WebcamResponse { axis } => *self.webcam_mut().response.get_or_insert_with(Default::default).slot_mut(*axis) = None,
            Key::WebcamResponseAll => self.webcam_mut().response = None,
            Key::KeepOldMod { game } => {
                let key = GameKey::new(game)?;
                let table = self.old_mods.get_or_insert_with(Default::default);
                table.keep = table.keep.without(&key);
            }
            Key::BoxArtAsk => self.box_art_mut().ask = None,
            Key::BoxArtOffered => self.box_art_mut().offered = None,
            Key::MouseLook { exe, field } => {
                let t = self.mouse_look_mut(exe);
                match field {
                    MouseLookKey::CountsPerDegree => t.counts_per_degree = None,
                    MouseLookKey::InvertYaw => t.invert_yaw = None,
                    MouseLookKey::InvertPitch => t.invert_pitch = None,
                    MouseLookKey::PauseOnCursor => t.pause_on_cursor = None,
                }
            }
            Key::StereoEnabled => self.stereo_mut().enabled = None,
            Key::StereoOutput => self.stereo_mut().output = None,
            Key::StereoDepth => self.stereo_mut().depth = None,
            Key::StereoPopOut => self.stereo_mut().pop_out = None,
            Key::StereoHudDepth => self.stereo_mut().hud_depth = None,
            Key::StereoSwapEyes => self.stereo_mut().swap_eyes = None,
            Key::VrMode => self.vr_mut().mode = None,
            Key::VrKey => self.vr_mut().key = None,
            Key::VrHeadsetTracking => self.vr_mut().headset_tracking = None,
            Key::VrResolution => self.vr_mut().resolution = None,
            Key::VrAutomaticResolution => self.vr_mut().automatic_resolution = None,
            Key::VrTurnAt => self.vr_mut().turn_at = None,
            Key::VrHeight => self.vr_mut().height = None,
        }
        Ok(())
    }

    fn tracker_mut(&mut self) -> &mut TrackerTable {
        self.tracker.get_or_insert_with(Default::default)
    }

    fn box_art_mut(&mut self) -> &mut BoxArtTable {
        self.box_art.get_or_insert_with(Default::default)
    }

    fn mouse_look_mut(&mut self, exe: &str) -> &mut MouseLookTable {
        self.mouse_look.get_or_insert_with(Default::default).entry(exe.to_string()).or_default()
    }

    fn stereo_mut(&mut self) -> &mut StereoTable {
        self.stereo.get_or_insert_with(Default::default)
    }

    fn vr_mut(&mut self) -> &mut VrTable {
        self.vr.get_or_insert_with(Default::default)
    }

    fn tracker_smoothing_mut(&mut self) -> &mut TrackerSmoothing {
        self.tracker_mut().smoothing.get_or_insert_with(Default::default)
    }

    fn webcam_mut(&mut self) -> &mut WebcamTable {
        self.webcam.get_or_insert_with(Default::default)
    }

    fn set_webcam_curve(&mut self, axis: Axis, curve: &Curve) {
        let a = self.webcam_response_mut(axis);
        a.linked = (!curve.linked).then_some(false);
        a.pos = (!curve.pos.is_empty()).then(|| CurveSide::of(&curve.pos));
        a.neg = (!curve.neg.is_empty()).then(|| CurveSide::of(&curve.neg));
    }

    fn webcam_response_mut(&mut self, axis: Axis) -> &mut WebcamAxisResponse {
        self.webcam_mut().response.get_or_insert_with(Default::default).axis_mut(axis)
    }

    fn webcam_smoothing_mut(&mut self) -> &mut WebcamSmoothing {
        self.webcam_mut().smoothing.get_or_insert_with(Default::default)
    }
}
