// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A game's own options file, where `game_files::Place::settings` puts it,
//! which the backend reads through core's ConfigOwner (native/common/src/config.cpp). A row
//! holding `default`, holding a value the backend refuses, or with no line takes the game's
//! fallback: the profile's own default where the profile gives the row one, else
//! Defaults.ini's value, else the built-in. Headstart edits the file by the editor's rules and
//! writes it only over the bytes it read.

use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use super::codec::{
    game_row, read_bool, read_hotkeys, write_bool, AimMode, FloatCodec, IntCodec, Raw, TrackingMode, DEFAULT_TOKEN,
};
use super::defaults::{
    accept, group, help, keys, read_defaults, read_players, row_index, unedited_key_problem, write_value, GlobalRow,
    GlobalValue, Group, KeyView, RowCodec, RowRead, AIM_MODE_ROWS, GLOBAL_ROWS, LIMIT_ROWS, NOT_APPLIED, POSITION,
    ROTATION, WRITTEN_BY_HEADSTART,
};
use super::defaults_file::{
    aim_mode, codec_view, global_value, text, tracking_mode, value_json, CodecView, Done, ValueJson,
};
use super::ini::{self, CanonicalIni, ReadStatus};
use super::profile::GameDefaults;
use super::store::{self, WriteError};
use crate::Error;

const UDP_PORT: &str = "UdpPort";
const ACCELA: &str = "Accela";
const ACCELA_PLAYERS: &str = "AccelaPlayers";

/// The lines core's renderer writes above the settings for a table named "Universal Head
/// Tracking" that has hotkey rows and rows that follow Defaults.ini.
const HEADER_LINES: [&str; 10] = [
    "; Universal Head Tracking head tracking settings.",
    "; Comments start with ; and go on their own line. Text after a value is part of the value.",
    "; Hotkeys are key names such as End, PageUp or Ctrl+Shift+Y. Separate several with commas; leave empty for none.",
    "; A setting set to default takes its value from Defaults.ini, which every head tracking mod",
    "; that keeps its settings in CameraUnlock.ini reads: %AppData%\\CameraUnlock\\Defaults.ini on",
    "; Windows, $XDG_CONFIG_HOME/CameraUnlock/Defaults.ini (normally ~/.config/CameraUnlock) on",
    "; Linux, under Wine and Proton too, and ~/Library/Application Support/CameraUnlock/Defaults.ini",
    "; on macOS. The log names the file it read. Change a setting in Defaults.ini to change it in",
    "; every game that has it set to default, or write a value here instead of default to change it",
    "; for this game only.",
];

/// The game's file for the backend DLL `dll` loaded into the executable `exe`, where
/// `game_files` puts it. It reads and moves nothing but the data-dir file beside `dll`.
pub fn path(dll: &Path, exe: &Path) -> Result<PathBuf, Error> {
    crate::game_files::Place::for_dll(dll, crate::game_files::Known::from_os()?)?.settings(exe)
}

/// What Headstart starts a game's file from where it has none: the lines core's renderer writes
/// before the first setting. A row with no line takes the game's fallback, as `default` does.
pub fn short_file() -> Vec<u8> {
    let mut lines: Vec<&str> = HEADER_LINES.to_vec();
    lines.extend(["", "[CameraUnlock]", "; Written by the mod. Leave this section in place.", "ConfigFormat=1", ""]);
    lines.join("\r\n").into_bytes()
}

/// Why Headstart does not edit a file the reader read as `doc`, when it does not.
pub fn not_edited(doc: &CanonicalIni) -> Option<String> {
    match doc.status {
        ReadStatus::Utf16 => Some(
            "This game's settings file is saved as UTF-16, which the backend cannot read, so it runs on the fallbacks. Save it as ANSI or UTF-8.".into(),
        ),
        ReadStatus::NulByte { line } => Some(format!(
            "Line {line} of this game's settings file holds a NUL byte, so the backend cannot read it and runs on the fallbacks."
        )),
        ReadStatus::Readable if !doc.stamped => {
            Some("This game's settings file has no [CameraUnlock] section, so HeadStart does not edit it.".into())
        }
        ReadStatus::Readable if doc.format > ini::CONFIG_FORMAT => Some(format!(
            "This game's settings file states ConfigFormat={}, a newer format than this version of HeadStart edits.",
            doc.format
        )),
        ReadStatus::Readable => None,
    }
}

#[derive(Debug, Clone)]
pub enum GameChange<'a> {
    /// Any global row but the two tracking-mode rows.
    Set {
        id: &'a str,
        value: GlobalValue,
    },
    TrackingMode(TrackingMode),
    AimMode(AimMode),
    /// Writes `default`, so the row takes the game's fallback again.
    Default {
        id: &'a str,
    },
}

fn plan(changes: &[GameChange]) -> Result<Vec<(&'static GlobalRow, String)>, String> {
    let row = |id: &str| -> Result<&'static GlobalRow, String> {
        row_index(id).map(|i| &GLOBAL_ROWS[i]).ok_or_else(|| format!("{id} is not a setting a game's file holds"))
    };
    let mut planned = Vec::new();
    for change in changes {
        match change {
            GameChange::Set { id, value } => {
                if [ROTATION, POSITION].contains(id) {
                    return Err(format!("{id} is written only with the other tracking-mode row, as a tracking mode"));
                }
                let row = row(id)?;
                planned.push((row, write_value(row, value).map_err(|e| e.to_string())?));
            }
            GameChange::TrackingMode(mode) => {
                let (rotation, position) = mode.encode();
                planned.push((row(ROTATION)?, write_bool(rotation).to_string()));
                planned.push((row(POSITION)?, write_bool(position).to_string()));
            }
            GameChange::AimMode(mode) => {
                let (t, f, s) = mode.encode();
                for (id, on) in AIM_MODE_ROWS.into_iter().zip([t, f, s]) {
                    planned.push((row(id)?, write_bool(on).to_string()));
                }
            }
            GameChange::Default { id } => planned.push((row(id)?, DEFAULT_TOKEN.to_string())),
        }
    }
    Ok(planned)
}

/// The edited bytes read with the same stamp and format, every planned row reads its new text,
/// and every other key reads as before.
fn verify(before: &CanonicalIni, after: &[u8], planned: &[(&GlobalRow, String)]) -> Result<(), String> {
    let c = ini::parse(after);
    let fail = |why: String| {
        Err(format!("the edit of this game's settings file did not read back, so nothing was written: {why}"))
    };
    if c.status != ReadStatus::Readable || !c.stamped || c.format != before.format {
        return fail(format!("it reads as {:?}, stamped {}, format {}", c.status, c.stamped, c.format));
    }
    for (row, text) in planned {
        if c.find(row.section, row.key).map(|v| v.value.as_slice()) != Some(text.as_bytes()) {
            return fail(format!("{} does not read {text}", row.key));
        }
    }
    let edited = |section: &[u8], key: &[u8]| {
        planned.iter().any(|(row, _)| {
            section.eq_ignore_ascii_case(row.section.as_bytes()) && key.eq_ignore_ascii_case(row.key.as_bytes())
        })
    };
    match unedited_key_problem(before, &c, edited) {
        Some(why) => fail(why),
        None => Ok(()),
    }
}

/// Applies `changes` to a game's file, `None` when there is none yet. Each change replaces
/// the last occurrence of its key or inserts it by the editor's rule, and every other byte is
/// kept. Values are written as the canonical codecs write them and only when every backend
/// reads them back as given, hotkeys only from the key names Defaults.ini takes.
pub fn edit_game(original: Option<&[u8]>, changes: &[GameChange]) -> Result<Vec<u8>, String> {
    let start = original.map_or_else(short_file, <[u8]>::to_vec);
    let before = ini::parse(&start);
    if let Some(why) = not_edited(&before) {
        return Err(why);
    }
    let planned = plan(changes)?;
    let edits: Vec<ini::Edit> = planned
        .iter()
        .map(|(row, text)| ini::Edit { section: row.section, key: row.key, value: text, insert_if_absent: true })
        .collect();
    let edited = ini::edit(&start, &edits).map_err(|e| format!("this game's settings file was not edited: {e}"))?;
    verify(&before, &edited, &planned)?;
    Ok(edited)
}

/// `[Network] UdpPort` when the file sets it to a port.
fn udp_port(bytes: &[u8]) -> Option<u16> {
    match game_row(&ini::parse(bytes), "Network", UDP_PORT, |v| IntCodec::new(1, 65535).read(v)) {
        Raw::Value(port) => Some(port as u16),
        _ => None,
    }
}

/// The port the game's file tells its backend to listen on, when it sets one.
pub fn read_udp_port(path: &Path) -> Result<Option<u16>, Error> {
    Ok(store::read(path).map_err(write_error)?.as_deref().and_then(udp_port))
}

fn write_error(e: WriteError) -> Error {
    match e {
        WriteError::Changed => Error::Invalid(format!("{e}")),
        WriteError::Io { what, source } => Error::Io { what, source },
    }
}

/// Writes the port the backend is to listen on into the game's file at `path`, creating the
/// file where there is none.
pub fn set_udp_port(path: &Path, port: u16) -> Result<(), Error> {
    let change = GameChange::Set { id: UDP_PORT, value: GlobalValue::Int(i32::from(port)) };
    write_changes(path, &[change], "UdpPort", "turn the game on again")
}

/// The tracker smoothing a game's backend applies: Accela at `amount` on the listed players,
/// after its jump gate.
#[derive(Debug, Clone, PartialEq)]
pub struct BackendSmoothing {
    pub amount: f32,
    /// Player numbers 1 to 8, in order.
    pub players: Vec<u8>,
}

/// Writes what Headstart tells a game's backend into its file at `path` in one write: the port
/// when one is given, and the tracker smoothing. Creates the file where there is none.
pub fn set_headstart_rows(path: &Path, port: Option<u16>, smoothing: &BackendSmoothing) -> Result<(), Error> {
    let mut changes = Vec::with_capacity(3);
    if let Some(port) = port {
        changes.push(GameChange::Set { id: UDP_PORT, value: GlobalValue::Int(i32::from(port)) });
    }
    changes.push(GameChange::Set { id: ACCELA, value: GlobalValue::Float(smoothing.amount) });
    changes.push(GameChange::Set { id: ACCELA_PLAYERS, value: GlobalValue::Players(smoothing.players.clone()) });
    let (what, again) = match port {
        Some(_) => ("its port and the tracker smoothing", "turn the game on again"),
        None => ("the tracker smoothing", "HeadStart tries again the next time it checks the games"),
    };
    write_changes(path, &changes, what, again)
}

/// `again` says what to do when the file changed under the write.
fn write_changes(path: &Path, changes: &[GameChange], what: &str, again: &str) -> Result<(), Error> {
    let _writing = store::WRITING.lock().expect("no writer panics holding the lock");
    let current = store::read(path).map_err(write_error)?;
    let edited =
        edit_game(current.as_deref(), changes).map_err(|why| Error::Invalid(format!("{}: {why}", path.display())))?;
    if current.as_deref() == Some(&edited[..]) {
        return Ok(());
    }
    store::write_checked(path, current.as_deref(), &edited).map_err(|e| match e {
        WriteError::Changed => Error::Invalid(format!(
            "{} changed while HeadStart was writing {what} into it; {again}",
            path.display()
        )),
        e => write_error(e),
    })
}

/// Where a game's file is and what its fallbacks come from.
pub struct GameSource<'a> {
    pub path: &'a Path,
    pub defaults_ini: &'a Path,
    /// The profile the backend picks for the game, as shown to the player, and what it
    /// defaults. `None` when the backend picks none.
    pub profile: Option<(String, GameDefaults)>,
    /// The backend's manifest name.
    pub backend: &'a str,
    /// The engine the game was identified as: one backend can hold engine generations whose
    /// camera paths differ (Unreal 4 and 5, and Unreal 3).
    pub engine: crate::engine::GameEngine,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GameOptions {
    pub path: String,
    /// The SHA-256 of the file's bytes, `None` when there is no file yet.
    pub identity: Option<String>,
    /// Why Headstart does not edit the file, when it does not.
    pub not_edited: Option<String>,
    pub profile: Option<String>,
    /// The profile has `[ads]`, so the aim mode means something in this game.
    pub ads: bool,
    /// The backend has a first person view for this game, so FirstPersonKey means something.
    pub first_person: bool,
    /// The backend can lift this game's own frame-rate limit, so FrameRateUnlock means something.
    pub frame_rate_unlock: bool,
    /// The backend can draw an FXAA pass into this game's frame, so Fxaa means something.
    pub fxaa: bool,
    /// The backend can draw this game's side mirrors from where the head is, so MirrorsEnabled
    /// means something.
    pub mirrors: bool,
    /// The backend can fill a wide screen where this game would draw black bars or stretch its
    /// picture, so Widescreen means something.
    pub widescreen: bool,
    /// A gate in this game's profile holds the pose for cutscenes alone, so CutsceneTracking
    /// means something.
    pub cutscenes: bool,
    /// Why this game keeps its own field of view whatever GameFov says: its backend cannot draw
    /// another (`crate::game_fov`), or its profile keeps the game's own (`[view] keep_game_fov`).
    /// `None` where GameFov applies.
    pub game_fov_own_only: Option<String>,
    /// Every global row but those Headstart writes itself (`WRITTEN_BY_HEADSTART`) and those its
    /// backends do not apply (`NOT_APPLIED`).
    pub rows: Vec<GameRowView>,
    pub keys: Vec<KeyView>,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GameRowView {
    pub id: &'static str,
    pub section: &'static str,
    pub key: &'static str,
    pub codec: CodecView,
    pub help: &'static str,
    pub group: Group,
    pub held: Held,
    /// The value `held` sets, when it is one Headstart can offer as a control: a hotkey naming a
    /// key code reads in the backend and still has none.
    pub value: Option<ValueJson>,
    /// The profile gives this row a default of its own, so Defaults.ini never reaches it.
    pub own: bool,
    /// What the row takes when the file does not set it.
    pub fallback: Fallback,
    pub note: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum Held {
    Missing,
    Default,
    Set {
        text: String,
    },
    /// The backend refuses the value and takes the fallback.
    Invalid {
        text: String,
        reason: String,
    },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum FallbackFrom {
    Profile,
    Defaults,
    BuiltIn,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Fallback {
    pub from: FallbackFrom,
    pub text: String,
    pub value: Option<ValueJson>,
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "kind", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum GameEdit {
    /// Any row the view shows but the two tracking-mode rows.
    Set {
        id: String,
        value: ValueJson,
    },
    TrackingMode {
        mode: String,
    },
    AimMode {
        mode: String,
    },
    /// Writes `default`, so the row takes the fallback again.
    UseDefault {
        id: String,
    },
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GameReport {
    pub outcome: Done,
    /// Read again after the write.
    pub options: GameOptions,
}

/// The profile's default for the row, as the backend hands it to the table.
fn own_text(d: &GameDefaults, id: &str) -> Option<String> {
    match id {
        "ToggleKey" => d.toggle_key.clone(),
        "CycleTrackingModeKey" => d.cycle_tracking_mode_key.clone(),
        "YawModeKey" => d.yaw_mode_key.clone(),
        "TrueFreeLookKey" => d.aim_mode_key.clone(),
        "FirstPersonKey" => d.first_person_key.clone(),
        "LightMultiplier" => d.light_multiplier.map(|m| FloatCodec::new(0.0, 5.0).write(m as f32)),
        "PositionLimitX" | "PositionLimitY" | "PositionLimitYDown" | "PositionLimitZ" | "PositionLimitZBack" => {
            let at = LIMIT_ROWS.iter().position(|r| *r == id).expect("a PositionLimit row");
            d.position_limits[at].map(|m| FloatCodec::new(0.0, 10.0).write(m as f32))
        }
        _ => None,
    }
}

/// A value as the backend reads it from the game's file: the native codecs and the schema's
/// ranges, hotkeys by core's C++ reader.
fn backend_reads(row: &GlobalRow, value: &[u8]) -> Result<(), String> {
    match row.codec {
        RowCodec::Bool => read_bool(value).map(drop),
        RowCodec::Int { min, max } => IntCodec::new(min, max).read(value).map(drop),
        RowCodec::Float { min, max } => FloatCodec::new(min, max).read(value).map(drop),
        RowCodec::Hotkeys => read_hotkeys(value).map(drop),
        RowCodec::Players => read_players(value).map(drop),
    }
}

fn row_view(
    doc: &CanonicalIni,
    row: &'static GlobalRow,
    own: Option<String>,
    defaults_read: Option<&RowRead>,
) -> GameRowView {
    let fallback = match (&own, defaults_read) {
        (Some(t), _) => Fallback {
            from: FallbackFrom::Profile,
            text: t.clone(),
            value: accept(row, t.as_bytes()).ok().map(|v| value_json(&v)),
        },
        (None, Some(RowRead::Accepted { text: t, value, .. })) => {
            Fallback { from: FallbackFrom::Defaults, text: text(t), value: Some(value_json(value)) }
        }
        (None, _) => Fallback {
            from: FallbackFrom::BuiltIn,
            text: row.built_in.to_string(),
            value: Some(value_json(&accept(row, row.built_in.as_bytes()).expect("a built-in reads"))),
        },
    };
    let held = match game_row(doc, row.section, row.key, |v| backend_reads(row, v).map(|()| text(v))) {
        Raw::Missing => Held::Missing,
        Raw::Default => Held::Default,
        Raw::Value(t) => Held::Set { text: t },
        Raw::Invalid(reason) => Held::Invalid {
            text: text(&doc.find(row.section, row.key).expect("an invalid row has a line").value),
            reason,
        },
    };
    let value = match &held {
        Held::Set { text } => accept(row, text.as_bytes()).ok().map(|v| value_json(&v)),
        _ => None,
    };
    GameRowView {
        id: row.id,
        section: row.section,
        key: row.key,
        codec: codec_view(row.codec),
        help: help(row.id),
        group: group(row.id),
        held,
        value,
        own: own.is_some(),
        fallback,
        note: None,
    }
}

/// The bool a row runs on: its own value, else its fallback's.
fn effective_bool(row: &GameRowView) -> Option<bool> {
    let fallback = || match row.fallback.value {
        Some(ValueJson::Bool(on)) => Some(on),
        _ => None,
    };
    match (&row.held, &row.value) {
        (Held::Set { .. }, Some(ValueJson::Bool(on))) => Some(*on),
        (Held::Set { .. }, _) => None,
        _ => fallback(),
    }
}

pub fn options(src: &GameSource) -> Result<GameOptions, Error> {
    let bytes = store::read(src.path).map_err(write_error)?;
    let defaults_bytes = store::read(src.defaults_ini).map_err(write_error)?;
    let defaults_read = defaults_bytes.as_deref().map(read_defaults);
    let doc = ini::parse(bytes.as_deref().unwrap_or_default());
    let game_defaults = src.profile.as_ref().map(|(_, d)| d.clone()).unwrap_or_default();
    let mut rows: Vec<GameRowView> = GLOBAL_ROWS
        .iter()
        .enumerate()
        .filter(|(_, row)| !WRITTEN_BY_HEADSTART.contains(&row.id) && !NOT_APPLIED.contains(&row.id))
        .map(|(i, row)| {
            let read = defaults_read.as_ref().and_then(|r| r.rows.get(i));
            row_view(&doc, row, own_text(&game_defaults, row.id), read)
        })
        .collect();
    let at = |id: &str| rows.iter().position(|r| r.id == id).expect("both tracking mode rows are shown");
    let (r, p) = (at(ROTATION), at(POSITION));
    if effective_bool(&rows[r]) == Some(false) && effective_bool(&rows[p]) == Some(false) {
        let note = format!(
            "{ROTATION} and {POSITION} both come out false here, which is no tracking mode, so the backend takes both from the fallback."
        );
        rows[r].note = Some(note.clone());
        rows[p].note = Some(note);
    }
    Ok(GameOptions {
        path: src.path.display().to_string(),
        identity: bytes.as_deref().map(store::identity),
        not_edited: bytes.as_ref().and_then(|_| not_edited(&doc)),
        profile: src.profile.as_ref().map(|(shown, _)| shown.clone()),
        ads: game_defaults.ads,
        first_person: game_defaults.first_person,
        frame_rate_unlock: game_defaults.frame_rate_unlock,
        fxaa: game_defaults.fxaa,
        mirrors: game_defaults.mirrors,
        widescreen: game_defaults.widescreen,
        cutscenes: game_defaults.cutscenes,
        game_fov_own_only: crate::game_fov::own_only(
            src.backend,
            src.engine,
            src.profile.as_ref().map(|(shown, _)| Path::new(shown.as_str())),
        )
        .map(str::to_string)
        .or_else(|| game_defaults.keep_game_fov.clone()),
        rows,
        keys: keys(),
    })
}

fn change(edit: &GameEdit) -> Result<GameChange<'_>, String> {
    let shown = |id: &str| {
        if id == UDP_PORT {
            Err(format!("{UDP_PORT} is set by HeadStart each time it turns the game on"))
        } else {
            Ok(())
        }
    };
    match edit {
        GameEdit::Set { id, value } => {
            shown(id)?;
            Ok(GameChange::Set { id, value: global_value(id, value)? })
        }
        GameEdit::TrackingMode { mode } => tracking_mode(mode).map(GameChange::TrackingMode),
        GameEdit::AimMode { mode } => aim_mode(mode).map(GameChange::AimMode),
        GameEdit::UseDefault { id } => {
            shown(id)?;
            Ok(GameChange::Default { id })
        }
    }
}

const CHANGED: &str = "This game's settings file changed since HeadStart read it, so nothing was written.";

/// Writes `edits` into the game's file when it still holds the bytes whose SHA-256 is
/// `expected` (`None`: when there is none, which is then created), and reads it again.
pub fn set_rows(src: &GameSource, expected: Option<&str>, edits: &[GameEdit]) -> Result<GameReport, Error> {
    let outcome = {
        let _writing = store::WRITING.lock().expect("no writer panics holding the lock");
        write(src.path, expected, edits)
    };
    Ok(GameReport { outcome, options: options(src)? })
}

fn write(path: &Path, expected: Option<&str>, edits: &[GameEdit]) -> Done {
    let changes = match edits.iter().map(change).collect::<Result<Vec<_>, _>>() {
        Ok(changes) => changes,
        Err(message) => return Done::Refused { message },
    };
    let current = match store::read(path) {
        Ok(current) => current,
        Err(e) => return Done::Failed { message: e.to_string() },
    };
    if current.as_deref().map(store::identity).as_deref() != expected {
        return Done::Changed { message: CHANGED.into() };
    }
    let edited = match edit_game(current.as_deref(), &changes) {
        Ok(edited) => edited,
        Err(message) => return Done::Refused { message },
    };
    if current.as_deref() == Some(&edited[..]) {
        return Done::Written;
    }
    if current.is_none() {
        let folder = path.parent().expect("a game's settings file is in a folder");
        if let Err(e) = std::fs::create_dir_all(folder) {
            return Done::Failed { message: format!("{} could not be created: {e}", folder.display()) };
        }
    }
    match store::write_checked(path, current.as_deref(), &edited) {
        Ok(()) => Done::Written,
        Err(WriteError::Changed) => Done::Changed { message: CHANGED.into() },
        Err(e) => Done::Failed { message: format!("This game's settings file was not written: {e}") },
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::prefs::codec::{Binding, HotkeyKey};
    use crate::prefs::keys::KEYS;

    fn key(name: &str) -> GlobalValue {
        GlobalValue::Hotkeys(vec![Binding {
            modifiers: 0,
            key: HotkeyKey::Named(KEYS.iter().position(|k| k.name == name).unwrap()),
        }])
    }

    fn s(bytes: &[u8]) -> String {
        String::from_utf8(bytes.to_vec()).unwrap()
    }

    #[cfg(windows)]
    #[test]
    fn the_file_is_named_for_the_game_in_the_folder_a_data_dir_file_names() {
        let dir = tempfile::tempdir().unwrap();
        let rig = dir.path().join("rig");
        std::fs::write(dir.path().join(crate::game_files::DATA_DIR_FILE), rig.display().to_string()).unwrap();
        let p = path(&dir.path().join("UniversalHeadTracking.Unreal.dll"), Path::new(r"D:\G\Wonderlands.exe")).unwrap();
        assert_eq!(p, rig.join("UniversalHeadTracking.Wonderlands.ini"));
    }

    #[test]
    fn a_new_file_is_the_header_the_stamp_and_the_edits() {
        assert_eq!(edit_game(None, &[]).unwrap(), short_file());
        let written = edit_game(None, &[GameChange::Set { id: UDP_PORT, value: GlobalValue::Int(5000) }]).unwrap();
        assert!(s(&written).ends_with("ConfigFormat=1\r\n\r\n[Network]\r\nUdpPort=5000\r\n"), "{}", s(&written));
        assert_eq!(udp_port(&written), Some(5000));
    }

    #[test]
    fn an_edit_keeps_every_other_byte() {
        let file = b"; mine\r\n[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort = default\r\n[Hotkeys]\r\nToggleKey=End\r\nOther=x\r\n";
        let edited = edit_game(
            Some(file),
            &[
                GameChange::Set { id: UDP_PORT, value: GlobalValue::Int(4343) },
                GameChange::Set { id: "ToggleKey", value: key("F9") },
                GameChange::Default { id: "YawModeKey" },
            ],
        )
        .unwrap();
        assert_eq!(
            s(&edited),
            "; mine\r\n[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort = 4343\r\n[Hotkeys]\r\nToggleKey=F9\r\nOther=x\r\nYawModeKey=default\r\n"
        );
    }

    #[test]
    fn modes_write_all_their_rows() {
        let edited = edit_game(
            None,
            &[GameChange::AimMode(AimMode::FreeLookMarker), GameChange::TrackingMode(TrackingMode::Rotation)],
        )
        .unwrap();
        assert!(s(&edited).ends_with(
            "[Position]\r\nTrueFreeLook=true\r\nFreeLookMarker=true\r\nStockSights=false\r\nPositionEnabled=false\r\n\r\n[General]\r\nRotationEnabled=true\r\n"
        ));
        assert!(edit_game(None, &[GameChange::Set { id: ROTATION, value: GlobalValue::Bool(false) }]).is_err());
    }

    #[test]
    fn refuses_a_file_it_does_not_edit_and_a_value_the_backend_refuses() {
        for file in [
            &b"[General]\r\nA=1\r\n"[..],
            b"[CameraUnlock]\r\nConfigFormat=2\r\n",
            b"\xFF\xFE",
            b"[CameraUnlock]\r\n\x00",
        ] {
            assert!(edit_game(Some(file), &[GameChange::Default { id: "ToggleKey" }]).is_err(), "{file:?}");
        }
        assert!(edit_game(None, &[GameChange::Set { id: "PositionLimitX", value: GlobalValue::Float(11.0) }]).is_err());
        assert!(edit_game(None, &[GameChange::Set { id: "CollisionMargin", value: GlobalValue::Float(1.0) }]).is_err());
    }

    #[test]
    fn verify_names_the_row_that_does_not_read_back_and_the_key_an_edit_lost_changed_or_added() {
        let file = |network: &str| format!("[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\n{network}");
        let before = ini::parse(file("UdpPort=5000\r\nFoo=1\r\n").as_bytes());
        let port = &GLOBAL_ROWS[row_index(UDP_PORT).unwrap()];
        let planned = [(port, "5001".to_string())];
        assert_eq!(verify(&before, file("UdpPort=5001\r\nFoo=1\r\n").as_bytes(), &planned), Ok(()));
        for (network, why) in [
            ("UdpPort=5001\r\nFoo=2\r\n", "[Network] Foo is lost or changed"),
            ("UdpPort=5001\r\n", "[Network] Foo is lost or changed"),
            ("UdpPort=5001\r\nFoo=1\r\nBar=1\r\n", "[Network] Bar is new"),
            ("UdpPort=5002\r\nFoo=1\r\n", "UdpPort does not read 5001"),
        ] {
            assert_eq!(
                verify(&before, file(network).as_bytes(), &planned),
                Err(format!(
                    "the edit of this game's settings file did not read back, so nothing was written: {why}"
                )),
                "{network}"
            );
        }
    }

    #[test]
    fn each_row_shows_what_it_holds_and_what_default_takes() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("UniversalHeadTracking.G.ini");
        let defaults_ini = dir.path().join("Defaults.ini");
        std::fs::write(&defaults_ini, "[Position]\r\nPositionLimitY=0.4\r\nStockSights=true\r\n[Hotkeys]\r\nToggleKey=F5\r\n").unwrap();
        std::fs::write(
            &game,
            "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=5000\r\n[Smoothing]\r\nLocalSmoothing=0.2\r\n[Position]\r\nPositionLimitX=99\r\nPositionLimitY=default\r\nCollisionReleaseSmoothing=0.2\r\n[Hotkeys]\r\nYawModeKey=0xBA\r\n",
        )
        .unwrap();
        let profile = GameDefaults {
            ads: true,
            toggle_key: Some("F10".into()),
            position_limits: [None, None, None, Some(0.15), None],
            ..Default::default()
        };
        let src = GameSource { path: &game, defaults_ini: &defaults_ini, profile: Some(("p.toml".into(), profile)), backend: "unreal", engine: crate::engine::GameEngine::UnrealEngine };
        let o = options(&src).unwrap();
        assert!(o.ads && o.not_edited.is_none() && o.identity.is_some());
        assert!(o.rows.iter().all(|r| r.id != UDP_PORT));
        let row = |id: &str| o.rows.iter().find(|r| r.id == id).unwrap().clone();

        let release = row("CollisionReleaseSmoothing");
        assert_eq!(
            (release.held, release.value, release.own),
            (Held::Set { text: "0.2".into() }, Some(ValueJson::Float(0.2)), false)
        );
        let raise = row("PositionLimitY");
        assert_eq!(raise.held, Held::Default);
        assert_eq!(
            raise.fallback,
            Fallback { from: FallbackFrom::Defaults, text: "0.4".into(), value: Some(ValueJson::Float(0.4)) }
        );
        let limit = row("PositionLimitX");
        assert!(matches!(limit.held, Held::Invalid { ref text, .. } if text == "99"));
        assert_eq!(limit.fallback.from, FallbackFrom::BuiltIn);
        let forward = row("PositionLimitZ");
        assert_eq!(
            (forward.own, forward.fallback.from, forward.fallback.text.as_str()),
            (true, FallbackFrom::Profile, "0.15")
        );
        let toggle = row("ToggleKey");
        assert_eq!(
            (toggle.held, toggle.own, toggle.fallback.from, toggle.fallback.text.as_str()),
            (Held::Missing, true, FallbackFrom::Profile, "F10")
        );
        let yaw_key = row("YawModeKey");
        assert_eq!((yaw_key.held, yaw_key.value), (Held::Set { text: "0xBA".into() }, None));
        // The aim mode is never the profile's: Defaults.ini's.
        let stock = row("StockSights");
        assert_eq!(
            (stock.own, stock.fallback.from, stock.fallback.value),
            (false, FallbackFrom::Defaults, Some(ValueJson::Bool(true)))
        );
        assert!(!row("WorldSpaceYaw").own);
        assert_eq!(row("LightMultiplier").fallback.text, "1.5");
    }

    #[test]
    fn edits_are_written_over_the_bytes_read_and_read_again() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("UniversalHeadTracking.G.ini");
        let defaults_ini = dir.path().join("Defaults.ini");
        let src = GameSource { path: &game, defaults_ini: &defaults_ini, profile: None, backend: "unreal", engine: crate::engine::GameEngine::UnrealEngine };
        assert_eq!(options(&src).unwrap().identity, None);

        let report = set_rows(&src, None, &[GameEdit::AimMode { mode: "stockSights".into() }]).unwrap();
        assert_eq!(report.outcome, Done::Written);
        let first = report.options.identity.clone().unwrap();
        let stock = report.options.rows.iter().find(|r| r.id == "StockSights").unwrap();
        assert_eq!(stock.held, Held::Set { text: "true".into() });

        let stale = set_rows(&src, None, &[GameEdit::UseDefault { id: "StockSights".into() }]).unwrap();
        assert_eq!(stale.outcome, Done::Changed { message: CHANGED.into() });
        let refused =
            set_rows(&src, Some(&first), &[GameEdit::Set { id: UDP_PORT.into(), value: ValueJson::Int(9) }]).unwrap();
        assert!(matches!(refused.outcome, Done::Refused { .. }));

        let report = set_rows(&src, Some(&first), &[GameEdit::UseDefault { id: "StockSights".into() }]).unwrap();
        assert_eq!(report.outcome, Done::Written);
        assert_eq!(report.options.rows.iter().find(|r| r.id == "StockSights").unwrap().held, Held::Default);
    }

    #[test]
    fn the_first_edit_makes_the_folder_the_file_goes_in() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("games").join("UniversalHeadTracking.G.ini");
        let defaults_ini = dir.path().join("Defaults.ini");
        let src = GameSource { path: &game, defaults_ini: &defaults_ini, profile: None, backend: "unreal", engine: crate::engine::GameEngine::UnrealEngine };
        let report = set_rows(&src, None, &[GameEdit::AimMode { mode: "stockSights".into() }]).unwrap();
        assert_eq!(report.outcome, Done::Written);
        assert!(game.is_file());
    }

    #[test]
    fn a_profile_that_keeps_the_games_fov_shows_its_reason_on_the_gamefov_row() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("g.ini");
        let none = dir.path().join("none.ini");
        let with = |keep: Option<&str>| GameDefaults { keep_game_fov: keep.map(str::to_string), ..Default::default() };
        let source = |profile: GameDefaults| GameSource {
            path: &game,
            defaults_ini: &none,
            profile: Some(("p.toml".into(), profile)),
            backend: "unreal",
            engine: crate::engine::GameEngine::UnrealEngine,
        };
        let kept = options(&source(with(Some("Each shot sets its own lens.")))).unwrap();
        assert_eq!(kept.game_fov_own_only.as_deref(), Some("Each shot sets its own lens."));
        assert_eq!(options(&source(with(None))).unwrap().game_fov_own_only, None);
    }

    #[test]
    fn both_tracking_rows_false_is_noted() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("g.ini");
        std::fs::write(&game, "[CameraUnlock]\r\nConfigFormat=1\r\n[General]\r\nRotationEnabled=false\r\n[Position]\r\nPositionEnabled=false\r\n").unwrap();
        let o =
            options(&GameSource { path: &game, defaults_ini: &dir.path().join("none.ini"), profile: None, backend: "unreal", engine: crate::engine::GameEngine::UnrealEngine }).unwrap();
        assert!(o.rows.iter().filter(|r| r.note.is_some()).count() == 2);
    }

    #[test]
    fn the_udp_port_goes_into_the_games_file() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("g.ini");
        assert_eq!(read_udp_port(&game).unwrap(), None);
        set_udp_port(&game, 50123).unwrap();
        assert_eq!(read_udp_port(&game).unwrap(), Some(50123));
        set_udp_port(&game, 50124).unwrap();
        assert_eq!(read_udp_port(&game).unwrap(), Some(50124));
        assert_eq!(s(&std::fs::read(&game).unwrap()).matches("UdpPort").count(), 1);
    }

    #[test]
    fn turning_a_game_on_writes_the_port_and_the_smoothing_and_a_change_only_the_smoothing() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("g.ini");
        let smoothing = BackendSmoothing { amount: 0.75, players: vec![2, 3] };
        set_headstart_rows(&game, Some(50123), &smoothing).unwrap();
        let first = s(&std::fs::read(&game).unwrap());
        let lines = |text: &str| text.lines().map(str::to_string).collect::<Vec<_>>();
        for line in ["UdpPort=50123", "Accela=0.75", "AccelaPlayers=2, 3"] {
            assert!(lines(&first).iter().any(|l| l == line), "{line} in {first}");
        }

        // A player's own row elsewhere in the file stays as it is.
        let edited = first.replacen("[Smoothing]", "[Smoothing]\r\nLocalSmoothing=0.4", 1);
        std::fs::write(&game, &edited).unwrap();
        set_headstart_rows(&game, None, &BackendSmoothing { amount: 0.5, players: vec![] }).unwrap();
        let after = s(&std::fs::read(&game).unwrap());
        let (was, now) = (lines(&edited), lines(&after));
        assert_eq!(was.len(), now.len());
        let changed: Vec<(&str, &str)> =
            was.iter().zip(&now).filter(|(a, b)| a != b).map(|(a, b)| (a.as_str(), b.as_str())).collect();
        assert_eq!(changed, vec![("Accela=0.75", "Accela=0.5"), ("AccelaPlayers=2, 3", "AccelaPlayers=")]);
        assert_eq!(read_udp_port(&game).unwrap(), Some(50123));
    }

    #[test]
    fn a_games_options_show_none_of_the_rows_headstart_writes_or_does_not_apply() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("g.ini");
        set_headstart_rows(&game, Some(50123), &BackendSmoothing { amount: 0.75, players: vec![1] }).unwrap();
        let o = options(&GameSource { path: &game, defaults_ini: &dir.path().join("none.ini"), profile: None, backend: "unreal", engine: crate::engine::GameEngine::UnrealEngine }).unwrap();
        for hidden in ["UdpPort", "LocalSmoothing", "RemoteSmoothing", "Accela", "AccelaPlayers"] {
            assert!(o.rows.iter().all(|r| r.id != hidden), "{hidden} is shown");
        }
    }
}
