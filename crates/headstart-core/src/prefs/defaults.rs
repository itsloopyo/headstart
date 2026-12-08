// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Defaults.ini, the per-user file every mod that keeps its settings in CameraUnlock.ini takes
//! its global rows from (cameraunlock-core docs/canonical-config.md, "The global defaults file"
//! and "For a launcher or another tool that edits the file"): the rows it holds, the rules a mod
//! reads them by, and an edit that writes only what those rules accept. Nothing here touches
//! the file system.
//!
//! `GLOBAL_ROWS` restates every canonical concept of data/config-schema.json with
//! `"global": true`, in the schema's order, and `HEADER_LINES` restates the lines before the
//! first section of data/fixtures/canonical-ini/global/Defaults.ini. The tests pin both.

use serde::Serialize;
use sha2::{Digest, Sha256};

use super::codec::{
    is_modifier_key, read_bool, read_hotkeys, write_bool, write_hotkeys, AimMode, Binding, FloatCodec, HotkeyKey,
    IntCodec, TrackingMode,
};
use super::ini::{self, trim, CanonicalIni, Edit, EditError, KeyValue, ReadStatus};
use super::keys::{KEYS, MODIFIERS};

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum RowCodec {
    Bool,
    Int {
        min: i32,
        max: i32,
    },
    Float {
        min: f32,
        max: f32,
    },
    /// A hotkey list, of the key names with a Windows virtual-key code only, less the Ctrl,
    /// Shift and Alt keys.
    Hotkeys,
    /// Player numbers 1 to 8, each once, separated by commas; empty for none.
    Players,
}

#[derive(Debug, PartialEq)]
pub struct GlobalRow {
    /// The schema's concept id.
    pub id: &'static str,
    pub section: &'static str,
    pub key: &'static str,
    pub codec: RowCodec,
    /// The value a game uses when Defaults.ini gives none, as the codec writes it: the
    /// concept's `canonical_default`, else its `default`.
    pub built_in: &'static str,
}

const fn row(id: &'static str, section: &'static str, codec: RowCodec, built_in: &'static str) -> GlobalRow {
    GlobalRow { id, section, key: id, codec, built_in }
}

const BOOL: RowCodec = RowCodec::Bool;
const HOTKEYS: RowCodec = RowCodec::Hotkeys;
const METRES: RowCodec = RowCodec::Float { min: 0.0, max: 10.0 };
const ZERO_TO_ONE: RowCodec = RowCodec::Float { min: 0.0, max: 1.0 };

pub const GLOBAL_ROWS: [GlobalRow; 32] = [
    row("UdpPort", "Network", RowCodec::Int { min: 1, max: 65535 }, "4242"),
    row("EnableOnStartup", "General", BOOL, "true"),
    row("LocalSmoothing", "Smoothing", ZERO_TO_ONE, "0.0"),
    row("RemoteSmoothing", "Smoothing", ZERO_TO_ONE, "0.15"),
    row("Accela", "Smoothing", ZERO_TO_ONE, "0.75"),
    row("AccelaPlayers", "Smoothing", RowCodec::Players, ""),
    row("WorldSpaceYaw", "General", BOOL, "true"),
    row("RotationEnabled", "General", BOOL, "true"),
    row("DataFreshnessMs", "General", RowCodec::Int { min: 1, max: i32::MAX }, "500"),
    row("PositionEnabled", "Position", BOOL, "true"),
    row("TrueFreeLook", "Position", BOOL, "false"),
    row("FreeLookMarker", "Position", BOOL, "false"),
    row("StockSights", "Position", BOOL, "false"),
    row("PositionLimitX", "Position", METRES, "0.3"),
    row("PositionLimitY", "Position", METRES, "0.2"),
    row("PositionLimitYDown", "Position", METRES, "0.2"),
    row("PositionLimitZ", "Position", METRES, "0.4"),
    row("PositionLimitZBack", "Position", METRES, "0.1"),
    row("CollisionEnabled", "Position", BOOL, "true"),
    row("CollisionReleaseSmoothing", "Position", ZERO_TO_ONE, "0.9"),
    row("ToggleKey", "Hotkeys", HOTKEYS, "End, Ctrl+Shift+Y"),
    row("CycleTrackingModeKey", "Hotkeys", HOTKEYS, "PageUp, Ctrl+Shift+G"),
    row("YawModeKey", "Hotkeys", HOTKEYS, "PageDown, Ctrl+Shift+H"),
    row("TrueFreeLookKey", "Hotkeys", HOTKEYS, "Insert, Ctrl+Shift+U"),
    row("FirstPersonKey", "Hotkeys", HOTKEYS, "ScrollLock, Ctrl+Shift+B"),
    row("LightMultiplier", "Light", RowCodec::Float { min: 0.0, max: 5.0 }, "1.5"),
    row("GameFov", "View", RowCodec::Float { min: 0.0, max: 140.0 }, "0.0"),
    row("FrameRateUnlock", "View", BOOL, "true"),
    row("Fxaa", "View", BOOL, "true"),
    row("CutsceneTracking", "View", BOOL, "false"),
    row("MirrorsEnabled", "View", BOOL, "true"),
    row("Widescreen", "View", BOOL, "true"),
];

/// Rows Headstart writes into each game it turns on, from its own settings: the port the backend
/// listens on, and the tracker smoothing (`game::set_headstart_rows`). Not the player's to edit.
pub const WRITTEN_BY_HEADSTART: [&str; 3] = ["UdpPort", "Accela", "AccelaPlayers"];
/// Rows Headstart's backends bind but do not apply: the fleet's mods smooth with them, and Headstart
/// smooths with Accela where its Tracker page says.
pub const NOT_APPLIED: [&str; 2] = ["LocalSmoothing", "RemoteSmoothing"];

/// The largest player number a players list holds.
const MAX_PLAYER: u8 = 8;

pub const ROTATION: &str = "RotationEnabled";
pub const POSITION: &str = "PositionEnabled";
/// The three rows of the aim mode, in `AimMode::encode`'s order.
pub const AIM_MODE_ROWS: [&str; 3] = ["TrueFreeLook", "FreeLookMarker", "StockSights"];
/// The five lean limit rows, in the order of `GameDefaults::position_limits`.
pub const LIMIT_ROWS: [&str; 5] =
    ["PositionLimitX", "PositionLimitY", "PositionLimitYDown", "PositionLimitZ", "PositionLimitZBack"];

#[cfg(test)]
pub fn global_row(id: &str) -> Option<&'static GlobalRow> {
    GLOBAL_ROWS.iter().find(|r| r.id == id)
}

/// Where a row sits on the Settings page and a game's page.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Group {
    Tracking,
    Aim,
    Leaning,
    Light,
    /// The picture's field of view (GameFov).
    View,
    Hotkeys,
    /// Collapsed under Advanced: rarely changed.
    Advanced,
    /// Not listed: Headstart writes it into each game, or its backends do not apply it.
    Hidden,
}

/// Where a global row is listed. Its label and what it does are locales/'s `option.<id>.label` and
/// `option.<id>.help`. An unknown id is a programming error.
pub fn group(id: &str) -> Group {
    match id {
        "EnableOnStartup" | "RotationEnabled" | "PositionEnabled" => Group::Tracking,
        "TrueFreeLook" | "FreeLookMarker" | "StockSights" => Group::Aim,
        "PositionLimitX" | "PositionLimitY" | "PositionLimitYDown" | "PositionLimitZ" | "PositionLimitZBack"
        | "CollisionEnabled" => Group::Leaning,
        "LightMultiplier" => Group::Light,
        "GameFov" | "FrameRateUnlock" | "Fxaa" | "CutsceneTracking" | "MirrorsEnabled" | "Widescreen" => Group::View,
        "ToggleKey" | "CycleTrackingModeKey" | "YawModeKey" | "TrueFreeLookKey" | "FirstPersonKey" => Group::Hotkeys,
        "WorldSpaceYaw" | "DataFreshnessMs" | "CollisionReleaseSmoothing" => Group::Advanced,
        "UdpPort" | "LocalSmoothing" | "RemoteSmoothing" | "Accela" | "AccelaPlayers" => Group::Hidden,
        other => unreachable!("{other} is not a global row"),
    }
}

/// The comment lines above the row's key in data/fixtures/canonical-ini/global/Defaults.ini,
/// joined with a space: what the row does, in the words the file itself gives a player.
pub fn help(id: &str) -> &'static str {
    match id {
        "UdpPort" => "UDP port the mod receives tracker data on (OpenTrack protocol).",
        "EnableOnStartup" => {
            "true: head tracking is on when the game starts. ToggleKey turns it on and off."
        }
        "LocalSmoothing" => {
            "Smoothing when the tracker runs on this PC. 0 is the least, 1 the most."
        }
        "RemoteSmoothing" => "Smoothing when the tracker is another device on the network, such as a phone. 0 is the least, 1 the most.",
        "Accela" => "How much the Accela filter smooths the trackers AccelaPlayers lists. 0 is the least, 1 the most.",
        "AccelaPlayers" => "Players whose tracker is smoothed with Accela, such as 2, 3. Leave empty for none.",
        "WorldSpaceYaw" => "true: yaw turns around the world's up axis. false: around the camera's own up axis.",
        "RotationEnabled" => "true: turning your head turns the view. Tracking mode at startup, with PositionEnabled. The mode hotkey changes both.",
        "DataFreshnessMs" => "Milliseconds a tracker packet stays current. Once the tracker has sent nothing for this long, the mod stops following it until data arrives again.",
        "PositionEnabled" => "true: moving your head moves the view. Tracking mode at startup, with RotationEnabled. The mode hotkey changes both.",
        "TrueFreeLook" => "false: while you aim down the sights, leaning keeps your eye on the sights. true: the weapon stays put and your head moves freely around it (true free look).",
        "FreeLookMarker" => "true, with TrueFreeLook=true: an aim marker shows where your shot will land while you aim down the sights. It does nothing while TrueFreeLook is false.",
        "StockSights" => "true: while you aim down the sights your head stops moving the view, apart from tilting it, so the sights sit in the centre as they do without head tracking. At the hip nothing changes.",
        "PositionLimitX" => "How far, in metres, leaning left or right can move the view.",
        "PositionLimitY" => "How far, in metres, raising your head can move the view.",
        "PositionLimitYDown" => "How far, in metres, lowering your head can move the view.",
        "PositionLimitZ" => "How far, in metres, leaning forward can move the view.",
        "PositionLimitZBack" => "How far, in metres, leaning back can move the view.",
        "CollisionEnabled" => "true: leaning stops at walls instead of moving the view through them. Only games whose mod sweeps the level for walls read this; the rest ignore it.",
        "CollisionReleaseSmoothing" => "How gently the view eases back out after a wall stopped a lean. 0 is the quickest, 1 the slowest.",
        "ToggleKey" => "Turns head tracking on and off.",
        "CycleTrackingModeKey" => "Changes the tracking mode: rotation and position, rotation only, position only.",
        "YawModeKey" => {
            "Switches yaw between the world's up axis and the camera's own (WorldSpaceYaw)."
        }
        "TrueFreeLookKey" => "Cycles the aim mode: sights locked, free look with a marker, true free look, stock sights (TrueFreeLook, FreeLookMarker, StockSights).",
        "FirstPersonKey" => "Switches the view between first person and the game's own camera, where the game has first person.",
        "LightMultiplier" => "How far the light turns for each degree your head turns. 1 matches the view, 0 keeps the light on your aim.",
        "GameFov" => "The game's field of view in vertical degrees; 60 is about 91 horizontal at 16:9. 0 keeps the game's own. Scopes and zoom keep their share of it.",
        "FrameRateUnlock" => "true (the default): lifts the game's own frame-rate limit where the mod can, at the game's normal speed. Set it false if another mod already unlocks this game's frame rate.",
        "Fxaa" => "true (the default): smooths the jagged edges of the game's 3D with FXAA where the mod can. It softens fine detail a little; set it false if the game already has anti-aliasing on.",
        "CutsceneTracking" => "true: head tracking stays on in the game's cutscenes, where the mod can tell them apart. false holds the view at centre while one plays.",
        "MirrorsEnabled" => "true (the default): the side mirrors show what is behind from where your head is, where the mod can draw them. Each mirror in view costs another pass over the scene; set it false to leave the mirrors as the game draws them. Read when the game starts.",
        "Widescreen" => "true (the default): a wide screen shows more of the scene at the sides, not black bars or a stretched picture, where the mod can; set it false to keep the game's own picture.",
        other => unreachable!("{other} is not a global row"),
    }
}

/// The key names a hotkey value in this file may name, in data/keys.json's order: those with a
/// Windows virtual-key code, less the Ctrl, Shift and Alt keys.
pub fn key_names() -> Vec<&'static str> {
    (0..KEYS.len()).filter(|&i| takes_key(i)).map(|i| KEYS[i].name).collect()
}

/// A key a hotkey may name, with the Windows virtual-key code Headstart's page reads a key press as.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub struct KeyView {
    pub name: &'static str,
    pub vk: u8,
}

/// `key_names`, each with its virtual-key code.
pub fn keys() -> Vec<KeyView> {
    (0..KEYS.len())
        .filter(|&i| takes_key(i))
        .map(|i| KeyView { name: KEYS[i].name, vk: KEYS[i].vk.expect("takes_key keeps keys with a code") })
        .collect()
}

fn takes_key(index: usize) -> bool {
    KEYS[index].vk.is_some() && !is_modifier_key(HotkeyKey::Named(index))
}

pub(super) fn row_index(id: &str) -> Option<usize> {
    GLOBAL_ROWS.iter().position(|r| r.id == id)
}

/// The comment lines a new Defaults.ini starts with, and the blank line after them.
pub const HEADER_LINES: [&str; 12] = [
    "; CameraUnlock head tracking defaults, read by every head tracking mod that keeps its",
    "; settings in CameraUnlock.ini. A game uses the value here for each setting its",
    "; CameraUnlock.ini sets to default. A value in a game's CameraUnlock.ini changes that game",
    "; only. The mods never change this file.",
    "; Comments start with ; and go on their own line. Text after a value is part of the value.",
    "; Hotkeys are key names such as End, PageUp or Ctrl+Shift+Y. Separate several with commas; leave empty for none.",
    "; Only these key names are read here: A to Z, Alpha0 to Alpha9, F1 to F24, Keypad0 to Keypad9,",
    "; KeypadPeriod, KeypadDivide, KeypadMultiply, KeypadMinus, KeypadPlus, UpArrow, DownArrow,",
    "; LeftArrow, RightArrow, Insert, Delete, Home, End, PageUp, PageDown, Backspace, Tab, Return,",
    "; Space, Escape, Pause, Print, Menu, Numlock, CapsLock, ScrollLock, LeftWindows, RightWindows.",
    "; A value holding any other key makes every game use its built-in keys for that action.",
    "",
];

/// What Headstart writes where no Defaults.ini exists, before the player's edits: the header,
/// then the stamp. A key the file leaves out reads as its built-in value.
pub fn short_file() -> Vec<u8> {
    let mut lines: Vec<&str> = HEADER_LINES.to_vec();
    lines.extend(["[CameraUnlock]", "ConfigFormat=1", ""]);
    lines.join("\r\n").into_bytes()
}

#[derive(Debug, Clone)]
pub enum GlobalValue {
    Bool(bool),
    Int(i32),
    Float(f32),
    Hotkeys(Vec<Binding>),
    /// Player numbers, in the order written.
    Players(Vec<u8>),
}

/// Floats compare by their bits, as the codec fixtures do.
impl PartialEq for GlobalValue {
    fn eq(&self, other: &Self) -> bool {
        match (self, other) {
            (GlobalValue::Bool(a), GlobalValue::Bool(b)) => a == b,
            (GlobalValue::Int(a), GlobalValue::Int(b)) => a == b,
            (GlobalValue::Float(a), GlobalValue::Float(b)) => a.to_bits() == b.to_bits(),
            (GlobalValue::Hotkeys(a), GlobalValue::Hotkeys(b)) => a == b,
            (GlobalValue::Players(a), GlobalValue::Players(b)) => a == b,
            _ => false,
        }
    }
}

fn takes_key_name(name: &[u8]) -> bool {
    (0..KEYS.len()).any(|i| takes_key(i) && name.eq_ignore_ascii_case(KEYS[i].name.as_bytes()))
}

/// Every mod refuses a hotkey value naming a key some mod cannot read, so a global key works in
/// every game or in none: the key after the last `+` of each item must be empty (the codec
/// then gives the grammar's reason), a modifier, or one of `key_names`. An alias, a `0x` code
/// or a Ctrl, Shift or Alt key such as `LeftShift` is refused like any other key.
fn key_name_problem(value: &[u8]) -> Option<String> {
    value.split(|&b| b == b',').find_map(|item| {
        let key = trim(item.rsplit(|&b| b == b'+').next().expect("rsplit yields a token"));
        let taken =
            key.is_empty() || MODIFIERS.iter().any(|m| key.eq_ignore_ascii_case(m.as_bytes())) || takes_key_name(key);
        (!taken).then(|| format!("{} is not one of the key names this file takes", String::from_utf8_lossy(key)))
    })
}

/// A row's value as every mod reads it from Defaults.ini: the concept's codec, its schema
/// range, and for a hotkey list the key-name rule first. `default` is a value like any other
/// here, and refused. The tracking-mode pair is `read_defaults`'s.
pub fn accept(row: &GlobalRow, value: &[u8]) -> Result<GlobalValue, String> {
    match row.codec {
        RowCodec::Bool => read_bool(value).map(GlobalValue::Bool),
        RowCodec::Int { min, max } => IntCodec::new(min, max).read(value).map(GlobalValue::Int),
        RowCodec::Float { min, max } => FloatCodec::new(min, max).read(value).map(GlobalValue::Float),
        RowCodec::Hotkeys => match key_name_problem(value) {
            Some(problem) => Err(problem),
            None => read_hotkeys(value).map(GlobalValue::Hotkeys),
        },
        RowCodec::Players => read_players(value).map(GlobalValue::Players),
    }
}

/// A players list as cameraunlock-core's PlayerListCodec reads it: numbers 1 to 8 separated by
/// commas, spaces and tabs around each allowed, each player once. Empty, or only spaces and
/// tabs, is no player.
pub fn read_players(value: &[u8]) -> Result<Vec<u8>, String> {
    let text = std::str::from_utf8(value).map_err(|_| "expected player numbers 1 to 8 separated by commas".to_string())?;
    let blank = |c: char| c == ' ' || c == '\t';
    if text.chars().all(blank) {
        return Ok(Vec::new());
    }
    let mut players = Vec::new();
    for item in text.split(',') {
        let item = item.trim_matches(blank);
        let n = match item.parse::<u8>() {
            Ok(n) if item.bytes().all(|b| b.is_ascii_digit()) && (1..=MAX_PLAYER).contains(&n) => n,
            _ => return Err(format!("'{item}' is not a player number from 1 to {MAX_PLAYER}")),
        };
        if players.contains(&n) {
            return Err(format!("player {n} is listed twice"));
        }
        players.push(n);
    }
    Ok(players)
}

/// The list as the codec writes it: `2, 3`, or empty for none.
pub fn write_players(players: &[u8]) -> String {
    players.iter().map(u8::to_string).collect::<Vec<_>>().join(", ")
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DefaultsStatus {
    Readable,
    /// Starts with a UTF-16 byte order mark.
    Utf16,
    NulByte {
        line: usize,
    },
    /// Read like any other, but states a ConfigFormat above 1, so nothing edits it.
    NewerFormat(i32),
}

impl DefaultsStatus {
    /// Why the mods read nothing from the file, in their words.
    pub fn unreadable_reason(self) -> Option<String> {
        match self {
            DefaultsStatus::Utf16 => Some("it is saved as UTF-16; save it as ANSI or UTF-8".to_string()),
            DefaultsStatus::NulByte { line } => Some(format!("line {line} holds a NUL byte")),
            DefaultsStatus::Readable | DefaultsStatus::NewerFormat(_) => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub enum RowRead {
    /// No line for the row: games use its built-in value.
    Missing,
    Accepted {
        line: usize,
        text: Vec<u8>,
        value: GlobalValue,
    },
    /// Games use `built_in` instead of `text`.
    Refused {
        line: usize,
        /// As the section's first header spells it.
        section: Vec<u8>,
        /// As the kept line spells it.
        key: Vec<u8>,
        text: Vec<u8>,
        reason: String,
        built_in: &'static str,
    },
}

#[derive(Debug, Clone, PartialEq)]
pub struct DefaultsRead {
    pub status: DefaultsStatus,
    /// One per `GLOBAL_ROWS` entry, in its order. Empty when the file is unreadable.
    pub rows: Vec<RowRead>,
}

impl DefaultsRead {
    #[cfg(test)]
    pub fn row(&self, id: &str) -> Option<&RowRead> {
        self.rows.get(row_index(id)?)
    }
}

fn locate<'a>(doc: &'a CanonicalIni, row: &GlobalRow) -> Option<(&'a [u8], &'a KeyValue)> {
    let section = doc.find_section(row.section)?;
    Some((&section.name, section.find(row.key)?))
}

fn refused(row: &GlobalRow, section: &[u8], found: &KeyValue, reason: String) -> RowRead {
    RowRead::Refused {
        line: found.line,
        section: section.to_vec(),
        key: found.key.clone(),
        text: found.value.clone(),
        reason,
        built_in: row.built_in,
    }
}

fn read_row(doc: &CanonicalIni, row: &GlobalRow) -> RowRead {
    let Some((section, found)) = locate(doc, row) else {
        return RowRead::Missing;
    };
    match accept(row, &found.value) {
        Ok(value) => RowRead::Accepted { line: found.line, text: found.value.clone(), value },
        Err(reason) => refused(row, section, found, reason),
    }
}

/// The tracking mode is one setting. Each row is its accepted value, or its built-in when
/// absent; a refused row, or a pair `preference_modes` does not list, refuses both rows the
/// file holds, so a mod with a two-state mode control and one with three take the same pair.
fn pair_problem(rows: &[RowRead]) -> Option<String> {
    let indices = [ROTATION, POSITION].map(|id| row_index(id).expect("both mode rows are global"));
    let refusals: Vec<String> = indices
        .iter()
        .filter_map(|&i| match &rows[i] {
            RowRead::Refused { reason, .. } => Some(format!("{}: {reason}", GLOBAL_ROWS[i].key)),
            _ => None,
        })
        .collect();
    if !refusals.is_empty() {
        return Some(format!("{}, and the two are read together as the tracking mode", refusals.join("; ")));
    }
    let [rotation, position] = indices.map(|i| match &rows[i] {
        RowRead::Accepted { value: GlobalValue::Bool(on), .. } => *on,
        _ => read_bool(GLOBAL_ROWS[i].built_in.as_bytes()).expect("a bool row's built-in reads"),
    });
    TrackingMode::decode(rotation, position).is_none().then(|| "both false is not a tracking mode".to_string())
}

/// Defaults.ini as every mod reads it (docs/canonical-config.md, "Reading it"). A section and
/// key match ASCII case-insensitively and the last occurrence wins; aliases, keys in another
/// section and keys no global concept has are not read. The stamp is not required, and a
/// missing, zero or non-numeric ConfigFormat reads as format 1.
pub fn read_defaults(bytes: &[u8]) -> DefaultsRead {
    read_parsed(&ini::parse(bytes))
}

fn status_of(doc: &CanonicalIni) -> DefaultsStatus {
    match doc.status {
        ReadStatus::Utf16 => DefaultsStatus::Utf16,
        ReadStatus::NulByte { line } => DefaultsStatus::NulByte { line },
        ReadStatus::Readable if doc.format > ini::CONFIG_FORMAT => DefaultsStatus::NewerFormat(doc.format),
        ReadStatus::Readable => DefaultsStatus::Readable,
    }
}

fn read_parsed(doc: &CanonicalIni) -> DefaultsRead {
    let status = status_of(doc);
    if status.unreadable_reason().is_some() {
        return DefaultsRead { status, rows: Vec::new() };
    }
    let mut rows: Vec<RowRead> = GLOBAL_ROWS.iter().map(|row| read_row(doc, row)).collect();
    if let Some(reason) = pair_problem(&rows) {
        for id in [ROTATION, POSITION] {
            let i = row_index(id).expect("both mode rows are global");
            if let Some((section, found)) = locate(doc, &GLOBAL_ROWS[i]) {
                rows[i] = refused(&GLOBAL_ROWS[i], section, found, reason.clone());
            }
        }
    }
    DefaultsRead { status, rows }
}

#[derive(Debug, Clone)]
pub enum DefaultsChange<'a> {
    /// Any global row but the two tracking-mode rows.
    Set { id: &'a str, value: GlobalValue },
    /// `RotationEnabled` and `PositionEnabled` together, as `preference_modes` lists the mode.
    TrackingMode(TrackingMode),
    /// `TrueFreeLook`, `FreeLookMarker` and `StockSights` together, as a mod's aim mode hotkey
    /// saves the mode.
    AimMode(AimMode),
}

#[derive(Debug, Clone, PartialEq)]
pub enum DefaultsEditError {
    /// UTF-16 or a NUL byte, with the reason the mods give.
    Unreadable(String),
    NewerFormat(i32),
    UnknownRow(String),
    /// A tracking-mode row set on its own, which could leave a pair that is no mode.
    ModeRow(String),
    WrongType {
        id: String,
        expected: &'static str,
    },
    /// A value the mods would refuse, with the reason they would give.
    Refused {
        id: String,
        reason: String,
    },
    Editor(EditError),
    /// The edited bytes did not read back as planned. A bug: nothing may be written.
    ReadBack(String),
}

impl std::fmt::Display for DefaultsEditError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            DefaultsEditError::Unreadable(reason) => {
                write!(f, "Defaults.ini is not edited: {reason}")
            }
            DefaultsEditError::NewerFormat(format) => write!(
                f,
                "Defaults.ini is not edited: it states ConfigFormat={format}, which a newer version wrote, and this version edits format {}",
                ini::CONFIG_FORMAT
            ),
            DefaultsEditError::UnknownRow(id) => {
                write!(f, "{id} is not a setting Defaults.ini holds")
            }
            DefaultsEditError::ModeRow(id) => write!(
                f,
                "{id} is written only with the other tracking-mode row, as a tracking mode"
            ),
            DefaultsEditError::WrongType { id, expected } => {
                write!(f, "{id} takes {expected}")
            }
            DefaultsEditError::Refused { id, reason } => write!(
                f,
                "{id} is not written, since every mod would refuse it: {reason}"
            ),
            DefaultsEditError::Editor(e) => write!(f, "{e}"),
            DefaultsEditError::ReadBack(why) => f.write_str(why),
        }
    }
}

/// A key code, a Ctrl, Shift or Alt key, a repeated binding or a modifier set that is not Ctrl,
/// Shift and Alt is refused here, because `write_hotkeys` cannot write it; a name without a
/// virtual-key code is refused by `accept` on the written text.
fn hotkey_binding_problem(bindings: &[Binding]) -> Option<String> {
    bindings.iter().enumerate().find_map(|(n, binding)| {
        if binding.modifiers >= 1 << MODIFIERS.len() {
            return Some(format!(
                "binding {} has modifier bits {:#b}, which are not a set of Ctrl, Shift and Alt",
                n + 1,
                binding.modifiers
            ));
        }
        match binding.key {
            HotkeyKey::Code(code) => return Some(format!("0x{code:X} is not one of the key names this file takes")),
            HotkeyKey::Named(index) if index >= KEYS.len() => return Some(format!("binding {} names no key", n + 1)),
            HotkeyKey::Named(index) if is_modifier_key(binding.key) => {
                return Some(format!("{} is not one of the key names this file takes", KEYS[index].name))
            }
            HotkeyKey::Named(_) => {}
        }
        bindings[..n].contains(binding).then(|| format!("binding {} repeats an earlier one", n + 1))
    })
}

/// The value as the canonical codec writes it, when every mod reads that text back as it.
pub(super) fn write_value(row: &GlobalRow, value: &GlobalValue) -> Result<String, DefaultsEditError> {
    let wrong_type = |expected| DefaultsEditError::WrongType { id: row.id.to_string(), expected };
    let refused = |reason| DefaultsEditError::Refused { id: row.id.to_string(), reason };
    let text = match (row.codec, value) {
        (RowCodec::Bool, GlobalValue::Bool(on)) => write_bool(*on).to_string(),
        (RowCodec::Bool, _) => return Err(wrong_type("true or false")),
        (RowCodec::Int { min, max }, GlobalValue::Int(n)) => IntCodec::new(min, max).try_write(*n).map_err(refused)?,
        (RowCodec::Int { .. }, _) => return Err(wrong_type("a whole number")),
        (RowCodec::Float { min, max }, GlobalValue::Float(x)) => {
            FloatCodec::new(min, max).try_write(*x).map_err(refused)?
        }
        (RowCodec::Float { .. }, _) => return Err(wrong_type("a number")),
        (RowCodec::Hotkeys, GlobalValue::Hotkeys(bindings)) => {
            if let Some(problem) = hotkey_binding_problem(bindings) {
                return Err(refused(problem));
            }
            write_hotkeys(bindings)
        }
        (RowCodec::Hotkeys, _) => return Err(wrong_type("a list of hotkeys")),
        (RowCodec::Players, GlobalValue::Players(players)) => write_players(players),
        (RowCodec::Players, _) => return Err(wrong_type("a list of player numbers")),
    };
    match accept(row, text.as_bytes()) {
        Ok(read) if read == *value => Ok(text),
        Ok(read) => Err(DefaultsEditError::ReadBack(format!(
            "{} written as '{text}' reads back as {read:?}, not {value:?}",
            row.id
        ))),
        Err(reason) => Err(refused(reason)),
    }
}

fn find_bytes<'a>(doc: &'a CanonicalIni, section: &[u8], key: &[u8]) -> Option<&'a KeyValue> {
    doc.sections
        .iter()
        .find(|s| s.name.eq_ignore_ascii_case(section))?
        .values
        .iter()
        .find(|v| v.key.eq_ignore_ascii_case(key))
}

/// What is wrong with the keys an edit was not to change, when something is: one of `before`'s
/// that `after` lost or reads differently, or one only `after` holds. `edited` tells whether a
/// section and key are an edited row's.
pub(super) fn unedited_key_problem(
    before: &CanonicalIni,
    after: &CanonicalIni,
    edited: impl Fn(&[u8], &[u8]) -> bool,
) -> Option<String> {
    for (from, to, what) in [(before, after, "lost or changed"), (after, before, "new")] {
        for section in &from.sections {
            for kv in section.values.iter().filter(|kv| !edited(&section.name, &kv.key)) {
                let same = find_bytes(to, &section.name, &kv.key)
                    .is_some_and(|other| other.key == kv.key && other.value == kv.value);
                if !same {
                    return Some(format!(
                        "[{}] {} is {what}",
                        String::from_utf8_lossy(&section.name),
                        String::from_utf8_lossy(&kv.key)
                    ));
                }
            }
        }
    }
    None
}

/// The edited bytes read with the same stamp and format, every planned
/// row reads its new value by the mods' rules, and every other key reads as before.
/// `b` is `ini::parse(before)`.
fn verify(
    before: &[u8],
    b: &CanonicalIni,
    after: &[u8],
    planned: &[(usize, GlobalValue)],
) -> Result<(), DefaultsEditError> {
    let hex = |bytes: &[u8]| format!("{:x}", Sha256::digest(bytes));
    let fail = |why: String| {
        Err(DefaultsEditError::ReadBack(format!(
            "the edit of Defaults.ini (SHA-256 {}) to SHA-256 {} did not read back: {why}",
            hex(before),
            hex(after)
        )))
    };
    let c = ini::parse(after);
    if c.status != ReadStatus::Readable || (c.stamped, c.format) != (b.stamped, b.format) {
        return fail(format!(
            "it reads as {:?}, stamped {}, format {}, where the original read as {:?}, stamped {}, format {}",
            c.status, c.stamped, c.format, b.status, b.stamped, b.format
        ));
    }
    let read = read_parsed(&c);
    for (index, value) in planned {
        match &read.rows[*index] {
            RowRead::Accepted { value: now, .. } if now == value => {}
            other => return fail(format!("{} reads as {other:?}", GLOBAL_ROWS[*index].id)),
        }
    }
    let edited = |section: &[u8], key: &[u8]| {
        planned.iter().any(|(i, _)| {
            section.eq_ignore_ascii_case(GLOBAL_ROWS[*i].section.as_bytes())
                && key.eq_ignore_ascii_case(GLOBAL_ROWS[*i].key.as_bytes())
        })
    };
    match unedited_key_problem(b, &c, edited) {
        Some(why) => fail(why),
        None => Ok(()),
    }
}

/// Edits a readable Defaults.ini of format 1 or below: each change replaces the last
/// occurrence of its key or inserts it by the editor's rule, and every other byte is kept.
/// Values are written as the canonical codecs write them and only when every mod reads them
/// back as given, and the result is read back before it is returned.
pub fn edit_defaults(original: &[u8], changes: &[DefaultsChange]) -> Result<Vec<u8>, DefaultsEditError> {
    let before = ini::parse(original);
    let status = status_of(&before);
    if let Some(reason) = status.unreadable_reason() {
        return Err(DefaultsEditError::Unreadable(reason));
    }
    if let DefaultsStatus::NewerFormat(format) = status {
        return Err(DefaultsEditError::NewerFormat(format));
    }
    let mut planned: Vec<(usize, GlobalValue, String)> = Vec::new();
    for change in changes {
        match change {
            DefaultsChange::Set { id, value } => {
                let index = row_index(id).ok_or_else(|| DefaultsEditError::UnknownRow(id.to_string()))?;
                if [ROTATION, POSITION].contains(id) {
                    return Err(DefaultsEditError::ModeRow(id.to_string()));
                }
                let text = write_value(&GLOBAL_ROWS[index], value)?;
                planned.push((index, value.clone(), text));
            }
            DefaultsChange::TrackingMode(mode) => {
                let (rotation, position) = mode.encode();
                for (id, on) in [(ROTATION, rotation), (POSITION, position)] {
                    let index = row_index(id).expect("both mode rows are global");
                    planned.push((index, GlobalValue::Bool(on), write_bool(on).to_string()));
                }
            }
            DefaultsChange::AimMode(mode) => {
                let (true_free_look, free_look_marker, stock_sights) = mode.encode();
                for (id, on) in AIM_MODE_ROWS.into_iter().zip([true_free_look, free_look_marker, stock_sights]) {
                    let index = row_index(id).expect("the aim mode rows are global");
                    planned.push((index, GlobalValue::Bool(on), write_bool(on).to_string()));
                }
            }
        }
    }
    let edits: Vec<Edit> = planned
        .iter()
        .map(|(index, _, text)| Edit {
            section: GLOBAL_ROWS[*index].section,
            key: GLOBAL_ROWS[*index].key,
            value: text,
            insert_if_absent: true,
        })
        .collect();
    let edited = ini::edit(original, &edits).map_err(DefaultsEditError::Editor)?;
    let values: Vec<(usize, GlobalValue)> = planned.into_iter().map(|(index, value, _)| (index, value)).collect();
    verify(original, &before, &edited, &values)?;
    Ok(edited)
}

/// The Defaults.ini Headstart writes where none exists: `short_file` with the changes.
pub fn new_defaults(changes: &[DefaultsChange]) -> Result<Vec<u8>, DefaultsEditError> {
    edit_defaults(&short_file(), changes)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_rows_headstart_writes_or_leaves_alone_are_hidden_and_every_row_listed_by_itself_has_its_words() {
        let english: serde_json::Value = serde_json::from_str(include_str!("../../../../locales/en.json")).unwrap();
        for row in GLOBAL_ROWS.iter() {
            let hidden = group(row.id) == Group::Hidden;
            assert_eq!(hidden, WRITTEN_BY_HEADSTART.contains(&row.id) || NOT_APPLIED.contains(&row.id), "{}", row.id);
            // The tracking mode and the aim mode are each listed as one control, with words of their own.
            let part = [ROTATION, POSITION].contains(&row.id) || AIM_MODE_ROWS.contains(&row.id);
            for words in ["label", "help"] {
                let key = format!("option.{}.{words}", row.id);
                assert_eq!(english[&key].is_string(), !hidden && !part, "{key}");
            }
        }
    }

    #[test]
    fn keys_are_key_names_with_their_codes() {
        let keys = super::keys();
        assert_eq!(keys.iter().map(|k| k.name).collect::<Vec<_>>(), key_names());
        assert!(keys.contains(&KeyView { name: "Y", vk: 0x59 }));
        assert!(keys.contains(&KeyView { name: "Home", vk: 0x24 }));
    }

    fn named(name: &str) -> HotkeyKey {
        HotkeyKey::Named(KEYS.iter().position(|k| k.name == name).unwrap())
    }

    fn keys(list: &[(u8, &str)]) -> GlobalValue {
        GlobalValue::Hotkeys(list.iter().map(|&(modifiers, name)| Binding { modifiers, key: named(name) }).collect())
    }

    fn set(id: &str, value: GlobalValue) -> DefaultsChange<'_> {
        DefaultsChange::Set { id, value }
    }

    fn text(bytes: &[u8]) -> String {
        String::from_utf8(bytes.to_vec()).unwrap()
    }

    fn header() -> String {
        HEADER_LINES.join("\r\n")
    }

    fn refused(id: &str, reason: &str) -> DefaultsEditError {
        DefaultsEditError::Refused { id: id.to_string(), reason: reason.to_string() }
    }

    #[test]
    fn a_new_file_is_the_header_the_stamp_and_the_edits() {
        assert_eq!(text(&short_file()), format!("{}\r\n[CameraUnlock]\r\nConfigFormat=1\r\n", header()));
        let empty = read_defaults(&short_file());
        assert_eq!(empty.status, DefaultsStatus::Readable);
        assert!(empty.rows.iter().all(|r| *r == RowRead::Missing));
        assert_eq!(new_defaults(&[]), Ok(short_file()));

        let written = new_defaults(&[
            set("ToggleKey", keys(&[(0, "F8"), (0b011, "End")])),
            DefaultsChange::TrackingMode(TrackingMode::Rotation),
            set("RemoteSmoothing", GlobalValue::Float(0.25)),
        ])
        .unwrap();
        assert_eq!(
            text(&written),
            format!(
                "{}\r\n[CameraUnlock]\r\nConfigFormat=1\r\n\r\n[Hotkeys]\r\nToggleKey=F8, Ctrl+Shift+End\r\n\r\n[General]\r\nRotationEnabled=true\r\n\r\n[Position]\r\nPositionEnabled=false\r\n\r\n[Smoothing]\r\nRemoteSmoothing=0.25\r\n",
                header()
            )
        );
        let read = read_defaults(&written);
        let accepted = |id| match read.row(id) {
            Some(RowRead::Accepted { value, .. }) => value.clone(),
            other => panic!("{id}: {other:?}"),
        };
        assert_eq!(accepted("ToggleKey"), keys(&[(0, "F8"), (0b011, "End")]));
        assert_eq!(accepted("RotationEnabled"), GlobalValue::Bool(true));
        assert_eq!(accepted("PositionEnabled"), GlobalValue::Bool(false));
        assert_eq!(accepted("RemoteSmoothing"), GlobalValue::Float(0.25));
        assert_eq!(read.row("UdpPort"), Some(&RowRead::Missing));
        assert_eq!(read.row("CollisionMargin"), None);
    }

    #[test]
    fn an_edit_keeps_every_other_byte_and_replaces_the_last_occurrence() {
        let original = b"; mine\n[network]\nudpport = 5000 \n# note\nFoo=bar\n[General]\nWorldSpaceYaw=yes\n[Network]\nUdpPort=5001\n[Mine]\nUdpPort=1\n";
        let edited = edit_defaults(
            original,
            &[set("UdpPort", GlobalValue::Int(4243)), set("PositionLimitZBack", GlobalValue::Float(0.05))],
        )
        .unwrap();
        assert_eq!(
            text(&edited),
            "; mine\n[network]\nudpport = 5000 \n# note\nFoo=bar\n[General]\nWorldSpaceYaw=yes\n[Network]\nUdpPort=4243\n[Mine]\nUdpPort=1\n\n[Position]\nPositionLimitZBack=0.05\n"
        );
        let edited = edit_defaults(original, &[set("UdpPort", GlobalValue::Int(5001))]).unwrap();
        assert_eq!(edited, original, "a value written over itself");
        assert_eq!(edit_defaults(original, &[]).unwrap(), original);
    }

    #[test]
    fn an_unstamped_file_and_an_old_format_number_are_edited() {
        let appended = "\r\n[General]\r\nWorldSpaceYaw=false\r\n";
        for (original, expected) in [
            (
                "[General]\r\nEnableOnStartup=true\r\n",
                "[General]\r\nEnableOnStartup=true\r\nWorldSpaceYaw=false\r\n".to_string(),
            ),
            ("[CameraUnlock]\r\nConfigFormat=0\r\n", format!("[CameraUnlock]\r\nConfigFormat=0\r\n{appended}")),
            ("[CameraUnlock]\r\nConfigFormat=one\r\n", format!("[CameraUnlock]\r\nConfigFormat=one\r\n{appended}")),
            ("[CameraUnlock]\r\n", format!("[CameraUnlock]\r\n{appended}")),
            ("", appended[2..].to_string()),
        ] {
            let edited = edit_defaults(original.as_bytes(), &[set("WorldSpaceYaw", GlobalValue::Bool(false))]);
            assert_eq!(edited.map(|b| text(&b)), Ok(expected), "{original}");
        }
    }

    #[test]
    fn an_unreadable_or_newer_file_is_refused_with_its_reason() {
        let utf16: Vec<u8> =
            b"\xFF\xFE".iter().copied().chain("[Network]\r\nUdpPort=5000\r\n".bytes().flat_map(|b| [b, 0])).collect();
        let change = [set("UdpPort", GlobalValue::Int(5001))];
        assert_eq!(read_defaults(&utf16), DefaultsRead { status: DefaultsStatus::Utf16, rows: Vec::new() });
        assert_eq!(
            edit_defaults(&utf16, &change),
            Err(DefaultsEditError::Unreadable("it is saved as UTF-16; save it as ANSI or UTF-8".to_string()))
        );
        let nul = b"[Network]\r\nUdpPort=5\x0000\r\n";
        assert_eq!(read_defaults(nul).status, DefaultsStatus::NulByte { line: 2 });
        assert_eq!(
            edit_defaults(nul, &change),
            Err(DefaultsEditError::Unreadable("line 2 holds a NUL byte".to_string()))
        );
        let newer = b"[CameraUnlock]\r\nConfigFormat=2\r\n[Network]\r\nUdpPort=5000\r\n";
        let read = read_defaults(newer);
        assert_eq!(read.status, DefaultsStatus::NewerFormat(2));
        assert!(matches!(read.row("UdpPort"), Some(RowRead::Accepted { line: 4, .. })));
        assert_eq!(edit_defaults(newer, &change), Err(DefaultsEditError::NewerFormat(2)));
    }

    #[test]
    fn a_value_the_mods_refuse_is_never_written() {
        let refusals = [
            (set("UdpPort", GlobalValue::Int(0)), refused("UdpPort", "expected a whole number from 1 to 65535")),
            (
                set("DataFreshnessMs", GlobalValue::Int(-1)),
                refused("DataFreshnessMs", "expected a whole number from 1 to 2147483647"),
            ),
            (
                set("LocalSmoothing", GlobalValue::Float(1.5)),
                refused("LocalSmoothing", "expected a number from 0.0 to 1.0"),
            ),
            (
                set("PositionLimitX", GlobalValue::Float(f32::NAN)),
                refused("PositionLimitX", "expected a number from 0.0 to 10.0"),
            ),
            (
                set("ToggleKey", keys(&[(0, "End"), (0, "Mouse4")])),
                refused("ToggleKey", "Mouse4 is not one of the key names this file takes"),
            ),
            (
                set("ToggleKey", keys(&[(0b001, "Clear")])),
                refused("ToggleKey", "Clear is not one of the key names this file takes"),
            ),
            (
                set("ToggleKey", keys(&[(0, "F8"), (0b011, "RightAlt")])),
                refused("ToggleKey", "RightAlt is not one of the key names this file takes"),
            ),
            (
                set("YawModeKey", GlobalValue::Hotkeys(vec![Binding { modifiers: 0b011, key: HotkeyKey::Code(0x10) }])),
                refused("YawModeKey", "0x10 is not one of the key names this file takes"),
            ),
            (
                set("YawModeKey", GlobalValue::Hotkeys(vec![Binding { modifiers: 0, key: HotkeyKey::Code(0xBA) }])),
                refused("YawModeKey", "0xBA is not one of the key names this file takes"),
            ),
            (
                set("YawModeKey", GlobalValue::Hotkeys(vec![Binding { modifiers: 0, key: HotkeyKey::Code(0x23) }])),
                refused("YawModeKey", "0x23 is not one of the key names this file takes"),
            ),
            (
                set("YawModeKey", keys(&[(0, "F9"), (0, "F9")])),
                refused("YawModeKey", "binding 2 repeats an earlier one"),
            ),
            (
                set("YawModeKey", GlobalValue::Hotkeys(vec![Binding { modifiers: 0b1000, key: named("F9") }])),
                refused("YawModeKey", "binding 1 has modifier bits 0b1000, which are not a set of Ctrl, Shift and Alt"),
            ),
            (
                set(
                    "YawModeKey",
                    GlobalValue::Hotkeys(vec![Binding { modifiers: 0, key: HotkeyKey::Named(KEYS.len()) }]),
                ),
                refused("YawModeKey", "binding 1 names no key"),
            ),
            (
                set("UdpPort", GlobalValue::Bool(true)),
                DefaultsEditError::WrongType { id: "UdpPort".to_string(), expected: "a whole number" },
            ),
            (
                set("WorldSpaceYaw", GlobalValue::Int(1)),
                DefaultsEditError::WrongType { id: "WorldSpaceYaw".to_string(), expected: "true or false" },
            ),
            (
                set("LightMultiplier", keys(&[])),
                DefaultsEditError::WrongType { id: "LightMultiplier".to_string(), expected: "a number" },
            ),
            (
                set("ToggleKey", GlobalValue::Float(1.0)),
                DefaultsEditError::WrongType { id: "ToggleKey".to_string(), expected: "a list of hotkeys" },
            ),
            (
                set("CollisionMargin", GlobalValue::Float(0.1)),
                DefaultsEditError::UnknownRow("CollisionMargin".to_string()),
            ),
            (
                set("RotationEnabled", GlobalValue::Bool(false)),
                DefaultsEditError::ModeRow("RotationEnabled".to_string()),
            ),
            (
                set("PositionEnabled", GlobalValue::Bool(false)),
                DefaultsEditError::ModeRow("PositionEnabled".to_string()),
            ),
        ];
        for (change, expected) in refusals {
            assert_eq!(edit_defaults(&short_file(), std::slice::from_ref(&change)), Err(expected.clone()), "{change:?}");
            assert_eq!(new_defaults(&[change]), Err(expected));
        }
        assert!(matches!(
            edit_defaults(
                b"",
                &[
                    DefaultsChange::TrackingMode(TrackingMode::Both),
                    DefaultsChange::TrackingMode(TrackingMode::Position),
                ]
            ),
            Err(DefaultsEditError::Editor(EditError::Unwritable(_)))
        ));
        assert_eq!(
            edit_defaults(b"", &[set("ToggleKey", keys(&[]))]).map(|b| text(&b)),
            Ok("[Hotkeys]\r\nToggleKey=\r\n".to_string()),
            "an empty list is written, and unbinds the action"
        );
    }

    #[test]
    fn a_mode_rewrites_both_rows_and_repairs_a_refused_pair() {
        let original = b"[General]\r\nRotationEnabled=maybe\r\n[Position]\r\nPositionEnabled=off\r\n";
        let read = read_defaults(original);
        let reason = "RotationEnabled: expected true or false, and the two are read together as the tracking mode";
        for id in ["RotationEnabled", "PositionEnabled"] {
            assert!(
                matches!(read.row(id), Some(RowRead::Refused { reason: r, built_in: "true", .. }) if r == reason),
                "{id}: {:?}",
                read.row(id)
            );
        }
        for mode in TrackingMode::ALL {
            let edited = edit_defaults(original, &[DefaultsChange::TrackingMode(mode)]).unwrap();
            let (rotation, position) = mode.encode();
            assert_eq!(
                text(&edited),
                format!("[General]\r\nRotationEnabled={rotation}\r\n[Position]\r\nPositionEnabled={position}\r\n")
            );
        }
        let both_false = b"[General]\r\nRotationEnabled=false\r\n[Position]\r\nPositionEnabled=no\r\n";
        assert!(matches!(
            read_defaults(both_false).row("PositionEnabled"),
            Some(RowRead::Refused { reason, .. }) if reason == "both false is not a tracking mode"
        ));
        let edited = edit_defaults(both_false, &[set("TrueFreeLook", GlobalValue::Bool(true))]).unwrap();
        assert!(
            text(&edited).contains("RotationEnabled=false\r\n"),
            "a refused pair nobody changes stays as the player wrote it"
        );
    }

    fn aim_rows(read: &DefaultsRead) -> [Option<bool>; 3] {
        AIM_MODE_ROWS.map(|id| match read.row(id) {
            Some(RowRead::Accepted { value: GlobalValue::Bool(on), .. }) => Some(*on),
            Some(RowRead::Missing) => None,
            other => panic!("{id}: {other:?}"),
        })
    }

    #[test]
    fn an_aim_mode_writes_all_three_rows_whatever_they_held() {
        let cases = [
            (AimMode::SightsLocked, "false", "false", "false"),
            (AimMode::FreeLookMarker, "true", "true", "false"),
            (AimMode::TrueFreeLook, "true", "false", "false"),
            (AimMode::StockSights, "false", "false", "true"),
        ];
        assert_eq!(cases.map(|c| c.0), AimMode::ALL);
        let stock_over_free_look = b"[Position]\r\nTrueFreeLook=true\r\nFreeLookMarker=true\r\nStockSights=true\r\n";
        for (mode, true_free_look, free_look_marker, stock_sights) in cases {
            let lines = format!(
                "TrueFreeLook={true_free_look}\r\nFreeLookMarker={free_look_marker}\r\nStockSights={stock_sights}\r\n"
            );
            let change = [DefaultsChange::AimMode(mode)];
            let created = new_defaults(&change).unwrap();
            assert_eq!(
                text(&created),
                format!("{}\r\n[CameraUnlock]\r\nConfigFormat=1\r\n\r\n[Position]\r\n{lines}", header()),
                "{mode:?}"
            );
            assert_eq!(
                edit_defaults(stock_over_free_look, &change).map(|b| text(&b)),
                Ok(format!("[Position]\r\n{lines}")),
                "{mode:?}"
            );
            let (a, b, c) = mode.encode();
            assert_eq!(aim_rows(&read_defaults(&created)), [Some(a), Some(b), Some(c)]);
            assert_eq!(edit_defaults(&created, &change), Ok(created.clone()), "{mode:?} written over itself");
        }
    }

    #[test]
    fn a_file_from_before_stock_sights_gains_the_line_only_when_the_aim_mode_is_written() {
        let older = b"[Position]\r\nTrueFreeLook=true\r\nPositionLimitX=0.25\r\n";
        assert_eq!(aim_rows(&read_defaults(older)), [Some(true), None, None]);
        let edited = edit_defaults(older, &[set("PositionLimitX", GlobalValue::Float(0.3))]).unwrap();
        assert_eq!(
            text(&edited),
            "[Position]\r\nTrueFreeLook=true\r\nPositionLimitX=0.3\r\n",
            "another row's edit adds no aim mode line"
        );
        let stock = edit_defaults(older, &[DefaultsChange::AimMode(AimMode::StockSights)]).unwrap();
        assert_eq!(aim_rows(&read_defaults(&stock)), [Some(false), Some(false), Some(true)]);
        assert!(text(&stock).contains("\r\nPositionLimitX=0.25\r\n"));
        let back = edit_defaults(&stock, &[DefaultsChange::AimMode(AimMode::TrueFreeLook)]).unwrap();
        assert_eq!(aim_rows(&read_defaults(&back)), [Some(true), Some(false), Some(false)]);
    }

    #[test]
    fn a_players_list_reads_and_writes_by_its_grammar() {
        assert_eq!(read_players(b""), Ok(vec![]));
        assert_eq!(read_players(b"  "), Ok(vec![]));
        assert_eq!(read_players(b"2, 3"), Ok(vec![2, 3]));
        assert_eq!(read_players(b"8,1"), Ok(vec![8, 1]));
        assert_eq!(read_players(b" 4 "), Ok(vec![4]));
        assert_eq!(read_players(b"\t3,02 "), Ok(vec![3, 2]), "as core reads it, tabs trimmed and 02 is 2");
        assert!(read_players(b"\r").is_err(), "core trims only spaces and tabs");
        for (bad, why) in [
            (&b"0"[..], "'0' is not a player number from 1 to 8"),
            (b"9", "'9' is not a player number from 1 to 8"),
            (b"2,", "'' is not a player number from 1 to 8"),
            (b"+2", "'+2' is not a player number from 1 to 8"),
            (b"2 3", "'2 3' is not a player number from 1 to 8"),
            (b"3, 3", "player 3 is listed twice"),
        ] {
            assert_eq!(read_players(bad), Err(why.to_string()), "{}", String::from_utf8_lossy(bad));
        }
        assert_eq!(write_players(&[2, 3]), "2, 3");
        assert_eq!(write_players(&[]), "");
    }

    #[test]
    fn every_row_writes_a_value_the_mods_read_back() {
        let mut changes = Vec::new();
        for row in GLOBAL_ROWS.iter() {
            let value = match row.codec {
                RowCodec::Bool => GlobalValue::Bool(row.built_in != "true"),
                RowCodec::Int { min, .. } => GlobalValue::Int(min),
                RowCodec::Float { max, .. } => GlobalValue::Float(max),
                RowCodec::Hotkeys => keys(&[(0b111, "F24"), (0, "Keypad0")]),
                RowCodec::Players => GlobalValue::Players(vec![2, 8, 1]),
            };
            if !["RotationEnabled", "PositionEnabled"].contains(&row.id) {
                changes.push((row.id, value));
            }
        }
        let batch: Vec<DefaultsChange> = changes
            .iter()
            .map(|(id, value)| set(id, value.clone()))
            .chain([DefaultsChange::TrackingMode(TrackingMode::Position)])
            .collect();
        let written = new_defaults(&batch).unwrap();
        let read = read_defaults(&written);
        for (id, value) in &changes {
            match read.row(id) {
                Some(RowRead::Accepted { value: now, .. }) => assert_eq!(now, value, "{id}"),
                other => panic!("{id}: {other:?}"),
            }
        }
        assert!(text(&written).contains("\r\nUdpPort=1\r\n"));
        assert!(text(&written).contains("\r\nLightMultiplier=5.0\r\n"));
        assert!(text(&written).contains("\r\nToggleKey=Ctrl+Shift+Alt+F24, Keypad0\r\n"));
        assert!(text(&written).contains("\r\nPositionEnabled=true\r\n"));
        assert_eq!(edit_defaults(&written, &batch), Ok(written.clone()), "the same batch again changes nothing");
    }

    #[test]
    fn verify_refuses_an_edit_that_does_not_read_back() {
        let before = b"[Network]\r\nUdpPort=5000\r\nFoo=1\r\n";
        let port = row_index("UdpPort").unwrap();
        let planned = [(port, GlobalValue::Int(5001))];
        assert_eq!(verify(before, &ini::parse(before), b"[Network]\r\nUdpPort=5001\r\nFoo=1\r\n", &planned), Ok(()));
        for after in [
            &b"[Network]\r\nUdpPort=5001\r\nFoo=2\r\n"[..],
            b"[Network]\r\nUdpPort=5001\r\nfoo=1\r\n",
            b"[Network]\r\nUdpPort=5001\r\n",
            b"[Network]\r\nUdpPort=5001\r\nFoo=1\r\nBar=1\r\n",
            b"[Network]\r\nUdpPort=5002\r\nFoo=1\r\n",
            b"[Network]\r\nFoo=1\r\n",
            b"[CameraUnlock]\r\n[Network]\r\nUdpPort=5001\r\nFoo=1\r\n",
            b"\xFF\xFE",
        ] {
            let result = verify(before, &ini::parse(before), after, &planned);
            assert!(
                matches!(&result, Err(DefaultsEditError::ReadBack(why)) if why.contains(&format!("{:x}", Sha256::digest(after)))),
                "{}: {result:?}",
                String::from_utf8_lossy(after)
            );
        }
    }

    #[test]
    fn every_edit_error_reads_as_a_sentence() {
        let errors = [
            DefaultsEditError::Unreadable("line 2 holds a NUL byte".to_string()),
            DefaultsEditError::NewerFormat(2),
            DefaultsEditError::UnknownRow("Foo".to_string()),
            DefaultsEditError::ModeRow("RotationEnabled".to_string()),
            DefaultsEditError::WrongType { id: "UdpPort".to_string(), expected: "a whole number" },
            refused("UdpPort", "expected a whole number from 1 to 65535"),
            DefaultsEditError::ReadBack("why".to_string()),
        ];
        let texts: Vec<String> = errors.iter().map(ToString::to_string).collect();
        assert_eq!(
            texts,
            [
                "Defaults.ini is not edited: line 2 holds a NUL byte",
                "Defaults.ini is not edited: it states ConfigFormat=2, which a newer version wrote, and this version edits format 1",
                "Foo is not a setting Defaults.ini holds",
                "RotationEnabled is written only with the other tracking-mode row, as a tracking mode",
                "UdpPort takes a whole number",
                "UdpPort is not written, since every mod would refuse it: expected a whole number from 1 to 65535",
                "why",
            ]
        );
    }
}
