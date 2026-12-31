// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The checked values the settings file holds: each is checked as it is read, so a value out of
//! range fails with its line.

use headstart_core::locale;
use headshot::response::{Point, Points, SENSITIVITY_RANGE};
use serde::de::Error as _;
use serde::{Deserialize, Deserializer, Serialize};

use super::{FOV_RANGE, MAX_TRACKER_PORT};
use crate::boxart::{ArtId, RawArtId};
use crate::stereo::{DEPTH_RANGE, HUD_DEPTH_RANGE, POP_OUT_RANGE};
use crate::vr::{HEIGHT_RANGE, RESOLUTION_RANGE, TURN_AT_RANGE};

macro_rules! checked {
    ($name:ident, $inner:ty, $read:ty, $check:expr) => {
        #[derive(Debug, Clone, Copy, PartialEq, Serialize)]
        #[serde(transparent)]
        pub struct $name($inner);

        impl $name {
            pub fn new(v: $read) -> Result<Self, String> {
                let check: fn($read) -> Result<$inner, String> = $check;
                check(v).map($name)
            }

            pub fn get(self) -> $inner {
                self.0
            }
        }

        impl<'de> Deserialize<'de> for $name {
            fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
                $name::new(<$read>::deserialize(d)?).map_err(D::Error::custom)
            }
        }
    };
}

checked!(Port, u16, i64, |n| {
    if (1..=MAX_TRACKER_PORT as i64).contains(&n) {
        Ok(n as u16)
    } else {
        Err(format!("the tracker port is {n}; it is from 1 to {MAX_TRACKER_PORT}, since players two to eight use the seven ports after it"))
    }
});
checked!(SendPort, u16, i64, |n| {
    if (1..=u16::MAX as i64).contains(&n) {
        Ok(n as u16)
    } else {
        Err(format!("the webcam's send_port is {n}; it is from 1 to {}", u16::MAX))
    }
});
checked!(Fov, f64, f64, |v| {
    if FOV_RANGE.contains(&v) {
        Ok(v)
    } else {
        Err(format!("the webcam's fov_deg is {v}; it is from {} to {} degrees", FOV_RANGE.start(), FOV_RANGE.end()))
    }
});
checked!(Amount, f64, f64, |v| {
    if (0.0..=1.0).contains(&v) {
        Ok(v)
    } else {
        Err(format!("a smoothing amount is {v}; it is from 0 to 1"))
    }
});
checked!(Sensitivity, f64, f64, |v| {
    if SENSITIVITY_RANGE.contains(&v) {
        Ok(v)
    } else {
        Err(format!("a webcam response sensitivity is {v}; it is from {} to {}", SENSITIVITY_RANGE.start(), SENSITIVITY_RANGE.end()))
    }
});

checked!(StereoDepth, f64, f64, |v| {
    if DEPTH_RANGE.contains(&v) {
        Ok(v)
    } else {
        Err(format!("the 3D depth is {v}; it is from {} to {}", DEPTH_RANGE.start(), DEPTH_RANGE.end()))
    }
});
checked!(StereoPopOut, f64, f64, |v| {
    if POP_OUT_RANGE.contains(&v) {
        Ok(v)
    } else {
        Err(format!("the 3D pop_out is {v}; it is from {} to {}", POP_OUT_RANGE.start(), POP_OUT_RANGE.end()))
    }
});
checked!(StereoHudDepth, f64, f64, |v| {
    if HUD_DEPTH_RANGE.contains(&v) {
        Ok(v)
    } else {
        Err(format!("the 3D hud_depth is {v}; it is from {} to {}", HUD_DEPTH_RANGE.start(), HUD_DEPTH_RANGE.end()))
    }
});
checked!(VrResolution, u32, i64, |v| {
    if RESOLUTION_RANGE.contains(&v) {
        Ok(v as u32)
    } else {
        Err(format!("the VR resolution is {v}; it is from {} to {} percent", RESOLUTION_RANGE.start(), RESOLUTION_RANGE.end()))
    }
});
checked!(VrTurnAt, u32, i64, |v| {
    if TURN_AT_RANGE.contains(&v) {
        Ok(v as u32)
    } else {
        Err(format!("the VR turn_at is {v}; it is from {} to {} degrees", TURN_AT_RANGE.start(), TURN_AT_RANGE.end()))
    }
});

checked!(VrHeight, u8, i64, |v| {
    if HEIGHT_RANGE.contains(&v) {
        Ok(v as u8)
    } else {
        Err(format!("the VR height is {v}; it is from {} to {} centimetres", HEIGHT_RANGE.start(), HEIGHT_RANGE.end()))
    }
});

/// One side of a webcam response curve, as the file holds it: `[head, out]` pairs from the
/// centre outward, which headshot-runtime takes as a side.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(transparent)]
pub struct CurveSide(Vec<[f64; 2]>);

impl CurveSide {
    pub fn of(points: &Points) -> CurveSide {
        CurveSide(points.iter().map(|p| [p.x, p.y]).collect())
    }

    pub fn points(&self) -> Points {
        Points::trusted(&self.pairs())
    }

    fn pairs(&self) -> Vec<Point> {
        self.0.iter().map(|&[x, y]| Point { x, y }).collect()
    }
}

impl<'de> Deserialize<'de> for CurveSide {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        let side = CurveSide(Vec::<[f64; 2]>::deserialize(d)?);
        Points::from_stored(&side.pairs()).map_err(|fault| D::Error::custom(format!("a side of a webcam response curve has {fault}")))?;
        Ok(side)
    }
}

/// The players whose tracker a game's backend smooths: numbers 1 to 8, each once, in order.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(transparent)]
pub struct Players(Vec<u8>);

impl Players {
    pub fn new(list: Vec<i64>) -> Result<Self, String> {
        let mut players = Vec::with_capacity(list.len());
        for n in list {
            if !(1..=crate::tracker::PLAYERS as i64).contains(&n) {
                return Err(format!("the tracker's smoothing players hold {n}; players are numbered 1 to {}", crate::tracker::PLAYERS));
            }
            if players.contains(&(n as u8)) {
                return Err(format!("the tracker's smoothing players hold {n} twice"));
            }
            players.push(n as u8);
        }
        players.sort_unstable();
        Ok(Players(players))
    }

    pub fn get(&self) -> &[u8] {
        &self.0
    }
}

impl<'de> Deserialize<'de> for Players {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        Players::new(Vec::<i64>::deserialize(d)?).map_err(D::Error::custom)
    }
}

/// A key of HeadStart's own as the in-game keys' list syntax, held as its canonical text.
/// Empty is no key.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(transparent)]
pub struct AppKey(String);

impl AppKey {
    pub fn new(text: &str) -> Result<Self, String> {
        let bindings = crate::recenter::parse(text).map_err(|e| format!("a key of HeadStart's: {e}"))?;
        Ok(AppKey(crate::recenter::write(&bindings)))
    }

    pub fn get(&self) -> &str {
        &self.0
    }
}

impl<'de> Deserialize<'de> for AppKey {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        AppKey::new(&String::deserialize(d)?).map_err(D::Error::custom)
    }
}

/// A language Headstart is in, by its code in locales/languages.json.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(transparent)]
pub struct LanguageCode(String);

impl LanguageCode {
    pub fn new(code: &str) -> Result<Self, String> {
        // A development build may have written it to the file a release build reads.
        if code != locale::PSEUDO && locale::language(code).is_none() {
            let all: Vec<&str> = locale::languages().iter().map(|l| l.code.as_str()).collect();
            return Err(format!("the language is {code:?}; it is one of {}", all.join(", ")));
        }
        Ok(LanguageCode(code.to_string()))
    }

    pub fn get(&self) -> &str {
        &self.0
    }
}

impl<'de> Deserialize<'de> for LanguageCode {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        LanguageCode::new(&String::deserialize(d)?).map_err(D::Error::custom)
    }
}

checked!(CountsPerDegree, f64, f64, |v| {
    if v.is_finite() && v > 0.0 {
        Ok(v)
    } else {
        Err(format!("counts_per_degree is {v}; it is a number above 0"))
    }
});

/// Box art ids, each once, in order: Steam app ids, then Microsoft Store package names, then
/// GOG games database ids.
#[derive(Debug, Clone, Default, PartialEq, Serialize)]
#[serde(transparent)]
pub struct ArtIds(Vec<ArtId>);

impl ArtIds {
    pub fn new(ids: &[RawArtId]) -> Result<Self, String> {
        let mut out = Vec::with_capacity(ids.len());
        for id in ids {
            out.push(ArtId::new(id).map_err(|e| format!("[box_art] offered holds {e}"))?);
        }
        out.sort_unstable();
        if let Some(twice) = out.windows(2).find(|w| w[0] == w[1]) {
            return Err(format!("[box_art] offered holds {} twice", twice[0]));
        }
        Ok(ArtIds(out))
    }

    pub fn get(&self) -> &[ArtId] {
        &self.0
    }

    pub(super) fn with(&self, more: &[RawArtId]) -> Result<Self, String> {
        let mut all = self.0.clone();
        for id in more {
            all.push(ArtId::new(id).map_err(|e| format!("[box_art] offered holds {e}"))?);
        }
        all.sort_unstable();
        all.dedup();
        Ok(ArtIds(all))
    }
}

impl<'de> Deserialize<'de> for ArtIds {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        ArtIds::new(&Vec::<RawArtId>::deserialize(d)?).map_err(D::Error::custom)
    }
}

/// Games by the catalog's game key, "<backend>/<game name>": each once, in order.
#[derive(Debug, Clone, Default, PartialEq, Serialize)]
#[serde(transparent)]
pub struct GameKeys(Vec<GameKey>);

impl GameKeys {
    pub fn new(mut keys: Vec<GameKey>) -> Result<Self, String> {
        keys.sort();
        if let Some(twice) = keys.windows(2).find(|w| w[0] == w[1]) {
            return Err(format!("the list holds {:?} twice", twice[0].get()));
        }
        Ok(GameKeys(keys))
    }

    pub fn get(&self) -> &[GameKey] {
        &self.0
    }

    pub fn with(&self, key: GameKey) -> Result<Self, String> {
        if self.0.contains(&key) {
            return Ok(self.clone());
        }
        GameKeys::new([self.0.clone(), vec![key]].concat())
    }

    pub fn without(&self, key: &GameKey) -> Self {
        GameKeys(self.0.iter().filter(|k| *k != key).cloned().collect())
    }
}

impl<'de> Deserialize<'de> for GameKeys {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        GameKeys::new(Vec::<GameKey>::deserialize(d)?).map_err(D::Error::custom)
    }
}

/// A catalog game key, "<backend>/<game name>": a backend name, a slash, and the profile's
/// game name, with no control characters and no spaces around either part.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(try_from = "String", into = "String")]
pub struct GameKey(String);

impl GameKey {
    pub fn new(key: &str) -> Result<GameKey, String> {
        let part = |p: &str| !p.is_empty() && p.trim() == p;
        let well_formed = key.split_once('/').is_some_and(|(backend, game)| part(backend) && part(game));
        if !well_formed || key.chars().any(char::is_control) {
            return Err(format!("{key:?} is not a game key, which reads <backend>/<game name> with no spaces around either part"));
        }
        Ok(GameKey(key.to_string()))
    }

    pub fn get(&self) -> &str {
        &self.0
    }
}

impl TryFrom<String> for GameKey {
    type Error = String;
    fn try_from(key: String) -> Result<Self, String> {
        GameKey::new(&key)
    }
}

impl From<GameKey> for String {
    fn from(key: GameKey) -> String {
        key.0
    }
}
