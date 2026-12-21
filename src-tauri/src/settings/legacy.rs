// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The choices in the settings.json an earlier Headstart kept, carried over into settings.toml.

use std::collections::BTreeMap;

use headshot::smoothing::{Engine, DEFAULT_KNOB};
use headstart_core::freelook::Tuning;
use headstart_core::opentrack::DEFAULT_PORT;
use serde::Deserialize;

use super::checked::{Amount, CountsPerDegree, Fov, Port};
use super::{File, MouseLookTable, TrackerTable, WebcamSmoothing, WebcamTable, VERSION};

/// The field of view that file was written with by default.
const OLD_DEFAULT_FOV_DEG: f64 = 56.0;

/// settings.json as an earlier Headstart wrote it: every value, defaults included.
#[derive(Debug, Deserialize)]
#[serde(default)]
struct Legacy {
    tracker_port: i64,
    mouse_look: BTreeMap<String, Tuning>,
    webcam: LegacyWebcam,
}

#[derive(Debug, Deserialize)]
#[serde(default)]
struct LegacyWebcam {
    camera: Option<String>,
    fov_deg: f64,
    smoothing: f64,
    engine: Engine,
}

impl Default for Legacy {
    fn default() -> Self {
        Legacy { tracker_port: DEFAULT_PORT as i64, mouse_look: BTreeMap::new(), webcam: LegacyWebcam::default() }
    }
}

impl Default for LegacyWebcam {
    fn default() -> Self {
        LegacyWebcam { camera: None, fov_deg: OLD_DEFAULT_FOV_DEG, smoothing: DEFAULT_KNOB, engine: Engine::default() }
    }
}

/// The choices in an earlier Headstart's settings.json. That file wrote every value, so one
/// equal to its default cannot be told from one never chosen; it is left out and reads as
/// today's default, which for the smoothing filter is now Headlock rather than that file's
/// Accela. A camera is always a choice.
pub(super) fn carry_over(text: &str) -> Result<File, String> {
    let old: Legacy = serde_json::from_str(text).map_err(|e| format!("it is not the settings JSON an earlier HeadStart wrote: {e}"))?;
    let mut file = File { version: VERSION, ..File::default() };
    if old.tracker_port != DEFAULT_PORT as i64 {
        file.tracker = Some(TrackerTable { port: Some(Port::new(old.tracker_port)?), ..TrackerTable::default() });
    }
    let w = &old.webcam;
    let smoothing = WebcamSmoothing {
        engine: (w.engine != Engine::default()).then_some(w.engine),
        amount: if w.smoothing != DEFAULT_KNOB { Some(Amount::new(w.smoothing)?) } else { None },
        moves: None,
        move_filter: None,
        move_amount: None,
    };
    file.webcam = Some(WebcamTable {
        camera: w.camera.clone(),
        fov_deg: if w.fov_deg != OLD_DEFAULT_FOV_DEG { Some(Fov::new(w.fov_deg)?) } else { None },
        smoothing: Some(smoothing),
        ask_camera: None,
        auto_start: None,
        send_port: None,
        camera_tilt: None,
        share: None,
        response: None,
    });
    let d = Tuning::default();
    let mut games = BTreeMap::new();
    for (exe, t) in &old.mouse_look {
        games.insert(
            exe.clone(),
            MouseLookTable {
                counts_per_degree: if t.counts_per_degree != d.counts_per_degree { Some(CountsPerDegree::new(t.counts_per_degree)?) } else { None },
                invert_yaw: (t.invert_yaw != d.invert_yaw).then_some(t.invert_yaw),
                invert_pitch: (t.invert_pitch != d.invert_pitch).then_some(t.invert_pitch),
                pause_on_cursor: (t.pause_on_cursor != d.pause_on_cursor).then_some(t.pause_on_cursor),
            },
        );
    }
    file.mouse_look = Some(games);
    file.prune();
    Ok(file)
}
