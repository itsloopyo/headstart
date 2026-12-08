// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A package's own settings (docs/packages.md, Settings). A package that has settings ships
//! `cameraunlock-settings.json`, which lists every row of the settings file it keeps in its
//! `{data}` folder: cameraunlock-core writes the list from the rows the package described to
//! it. Headstart shows those rows and edits that file, and knows nothing else of what a
//! package's settings are.

use std::collections::BTreeSet;
use std::path::Path;

use serde::{Deserialize, Serialize};

use crate::prefs::codec::{self, FloatCodec, IntCodec};
use crate::prefs::defaults::{self, KeyView};
use crate::prefs::game::Held;
use crate::prefs::ini::{self, ReadStatus};
use crate::prefs::store::{self, WriteError};
use crate::Error;

/// The list of a package's settings, at the top of its folder.
pub const SETTINGS_FILE: &str = "cameraunlock-settings.json";

/// What a row holds when it takes Defaults.ini's value.
const DEFAULT_WORD: &str = "default";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RawSchema {
    schema: u32,
    file: String,
    rows: Vec<RawRow>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RawRow {
    section: String,
    key: String,
    label: String,
    help: String,
    kind: String,
    default: String,
    follows_defaults: bool,
    live: bool,
    /// Whether the package's own saves change the row, which says nothing of an edit made here.
    #[serde(rename = "writable")]
    _writable: bool,
    min: Option<f64>,
    max: Option<f64>,
    choices: Option<Vec<String>>,
}

/// What a row's value is, and what it may be.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "camelCase")]
pub enum Kind {
    Bool,
    Int { min: i32, max: i32 },
    /// The bounds as the list gives them: 0.1 as a double is below 0.1 as a float, and the
    /// package takes both.
    Float { min: f64, max: f64 },
    /// The words the file takes, in the package's order.
    Enum { choices: Vec<String> },
    Text,
    Hotkeys,
}

impl Kind {
    /// `value` as the file spells it, or why the row refuses it.
    fn spelled(&self, value: &str) -> Result<String, String> {
        let bytes = value.as_bytes();
        match self {
            Kind::Bool => codec::read_bool(bytes).map(|b| codec::write_bool(b).to_string()),
            Kind::Int { min, max } => {
                let codec = IntCodec::new(*min, *max);
                codec.read(bytes).map(|n| codec.write(n))
            }
            Kind::Float { min, max } => {
                let any = FloatCodec::new(f32::MIN, f32::MAX);
                let number = any.read(bytes)?;
                let wide: f64 = value.parse().expect("the float codec read it as a number");
                if wide < *min || wide > *max {
                    return Err(format!("expected a number from {min} to {max}"));
                }
                Ok(any.write(number))
            }
            Kind::Enum { choices } => choices
                .iter()
                .find(|c| c.eq_ignore_ascii_case(value))
                .cloned()
                .ok_or_else(|| format!("expected one of {}", choices.join(", "))),
            Kind::Text => Ok(value.trim_matches(' ').to_string()),
            Kind::Hotkeys => codec::read_hotkeys(bytes).map(|b| codec::write_hotkeys(&b)),
        }
    }
}

/// One row of a package's settings file.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Row {
    pub section: String,
    pub key: String,
    pub label: String,
    pub help: String,
    #[serde(flatten)]
    pub kind: Kind,
    /// What the row has when the file does not set it, as the file spells it. For a row that
    /// follows Defaults.ini, what it has when Defaults.ini does not set it either.
    pub default: String,
    /// The row takes Defaults.ini's value unless the file sets one, and holds the word
    /// `default` to say so.
    pub follows_defaults: bool,
    /// The package reads the row again while the game runs. Any other applies at the next start.
    pub live: bool,
}

/// A package's `cameraunlock-settings.json`.
#[derive(Debug, Clone, PartialEq)]
pub struct Schema {
    /// The settings file's name, in the package's `{data}` folder.
    pub file: String,
    pub rows: Vec<Row>,
}

fn invalid(what: String) -> Error {
    Error::Invalid(what)
}

/// A section, key or enum word the INI editor writes as given: printable ASCII with no space.
fn check_name(name: &str, what: &str) -> Result<(), Error> {
    let plain = !name.is_empty() && name.bytes().all(|b| (0x21..=0x7E).contains(&b));
    if !plain || name.contains(['[', ']', '=', ';', '#', ',']) {
        return Err(invalid(format!("{what} is not a name a settings file takes")));
    }
    Ok(())
}

/// The kind `r`, the row named `row`, lists, with its range or its choices.
fn kind_of(r: &RawRow, row: &str) -> Result<Kind, Error> {
    let range = |kind: &str| match (r.min, r.max) {
        (Some(min), Some(max)) if min.is_finite() && max.is_finite() && min <= max => Ok((min, max)),
        _ => Err(invalid(format!("{row} is {kind} and has no min and max that make a range"))),
    };
    Ok(match r.kind.as_str() {
        "bool" => Kind::Bool,
        "int" => {
            let (min, max) = range("an int")?;
            let whole = |n: f64| (n.fract() == 0.0 && n >= f64::from(i32::MIN) && n <= f64::from(i32::MAX)).then_some(n as i32);
            match (whole(min), whole(max)) {
                (Some(min), Some(max)) => Kind::Int { min, max },
                _ => return Err(invalid(format!("{row} is an int whose min or max is not a whole number it can hold"))),
            }
        }
        "float" => {
            let (min, max) = range("a float")?;
            Kind::Float { min, max }
        }
        "enum" => match &r.choices {
            Some(choices) if !choices.is_empty() => {
                for (n, choice) in choices.iter().enumerate() {
                    check_name(choice, &format!("{row}: the choice \"{choice}\""))?;
                    if choices[..n].iter().any(|c| c.eq_ignore_ascii_case(choice)) {
                        return Err(invalid(format!("{row} lists the choice {choice} twice")));
                    }
                }
                Kind::Enum { choices: choices.clone() }
            }
            _ => return Err(invalid(format!("{row} is an enum with no choices"))),
        },
        "text" => Kind::Text,
        "hotkeys" => Kind::Hotkeys,
        other => return Err(invalid(format!("{row} is of kind \"{other}\", which this Headstart does not know: update Headstart to change it"))),
    })
}

impl Schema {
    /// Reads `text`, the settings list at `what`, and checks every row can be shown and written.
    pub fn parse(text: &str, what: &str) -> Result<Schema, Error> {
        let raw: RawSchema = serde_json::from_str(text).map_err(|e| invalid(format!("{what} does not parse: {e}")))?;
        if raw.schema != 1 {
            return Err(invalid(format!("{what} is schema {}, and this Headstart reads schema 1", raw.schema)));
        }
        let named = raw.file.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-' | b'_')) && !raw.file.starts_with('.');
        if !named || !raw.file.to_ascii_lowercase().ends_with(".ini") {
            return Err(invalid(format!("{what} names the settings file \"{}\", which is not an .ini file's name", raw.file)));
        }
        let mut seen = BTreeSet::new();
        let mut rows = Vec::with_capacity(raw.rows.len());
        for r in raw.rows {
            let row = format!("{what}: [{}] {}", r.section, r.key);
            check_name(&r.section, &format!("{row}: the section"))?;
            check_name(&r.key, &format!("{row}: the key"))?;
            if !seen.insert((r.section.to_ascii_lowercase(), r.key.to_ascii_lowercase())) {
                return Err(invalid(format!("{row} is listed twice")));
            }
            let kind = kind_of(&r, &row)?;
            if !matches!(kind, Kind::Int { .. } | Kind::Float { .. }) && (r.min.is_some() || r.max.is_some()) {
                return Err(invalid(format!("{row} has a min or max and is not a number")));
            }
            if !matches!(kind, Kind::Enum { .. }) && r.choices.is_some() {
                return Err(invalid(format!("{row} has choices and is not an enum")));
            }
            let default = kind.spelled(&r.default).map_err(|why| invalid(format!("{row}: its default \"{}\" is not a value it takes: {why}", r.default)))?;
            rows.push(Row { section: r.section, key: r.key, label: r.label, help: r.help, kind, default, follows_defaults: r.follows_defaults, live: r.live });
        }
        Ok(Schema { file: raw.file, rows })
    }
}

/// A row and what the settings file holds for it.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RowView {
    #[serde(flatten)]
    pub row: Row,
    pub held: Held,
    /// What the game has for the row while the file does not set it: Defaults.ini's value for
    /// a row that follows it, when Defaults.ini sets one the row takes, else the row's default.
    pub fallback: String,
}

/// A package's settings as the page shows them.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SettingsView {
    pub path: String,
    /// The SHA-256 of the file's bytes, `None` when there is no file yet.
    pub identity: Option<String>,
    /// Why Headstart does not edit the file, when it does not.
    pub not_edited: Option<String>,
    pub rows: Vec<RowView>,
    pub keys: Vec<KeyView>,
}

/// One change to a package's settings file: `value` for the row, or with `None` the row put
/// back to what a new file gives it.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct RowEdit {
    pub section: String,
    pub key: String,
    pub value: Option<String>,
}

fn write_error(e: WriteError) -> Error {
    match e {
        WriteError::Changed => invalid(e.to_string()),
        WriteError::Io { what, source } => Error::Io { what, source },
    }
}

fn unreadable(status: ReadStatus) -> Option<String> {
    match status {
        ReadStatus::Readable => None,
        ReadStatus::Utf16 => Some("the file is UTF-16, and a settings file is UTF-8".to_string()),
        ReadStatus::NulByte { line } => Some(format!("line {line} of the file holds a NUL byte")),
    }
}

fn view_of(schema: &Schema, path: &Path, bytes: Option<&[u8]>, defaults: Option<&[u8]>) -> SettingsView {
    let doc = ini::parse(bytes.unwrap_or_default());
    let defaults = ini::parse(defaults.unwrap_or_default());
    let rows = schema
        .rows
        .iter()
        .map(|row| {
            let held = match doc.find(&row.section, &row.key) {
                None => Held::Missing,
                Some(found) => {
                    let text = String::from_utf8_lossy(&found.value).into_owned();
                    match row.kind.spelled(&text) {
                        Ok(spelled) => Held::Set { text: spelled },
                        // A row that does not follow Defaults.ini reads the word as its own
                        // default too, or refuses it and takes its default.
                        Err(_) if text.eq_ignore_ascii_case(DEFAULT_WORD) => Held::Default,
                        Err(reason) => Held::Invalid { text, reason },
                    }
                }
            };
            let from_defaults = defaults
                .find(&row.section, &row.key)
                .filter(|_| row.follows_defaults)
                .and_then(|found| row.kind.spelled(&String::from_utf8_lossy(&found.value)).ok());
            RowView { row: row.clone(), held, fallback: from_defaults.unwrap_or_else(|| row.default.clone()) }
        })
        .collect();
    SettingsView {
        path: path.display().to_string(),
        identity: bytes.map(store::identity),
        not_edited: unreadable(doc.status),
        rows,
        keys: defaults::keys(),
    }
}

/// The settings `schema` lists, with what the file in the package's data folder `data` holds
/// and what Defaults.ini at `defaults_ini` gives the rows that follow it.
pub fn view(schema: &Schema, data: &Path, defaults_ini: &Path) -> Result<SettingsView, Error> {
    let path = data.join(&schema.file);
    let bytes = store::read(&path).map_err(write_error)?;
    let defaults = store::read(defaults_ini).map_err(write_error)?;
    Ok(view_of(schema, &path, bytes.as_deref(), defaults.as_deref()))
}

/// Writes `edits` into the settings file in `data`, which must still be the file `expected`
/// names (`SettingsView::identity`), and returns the settings as they then are. Only rows
/// `schema` lists are written, each with a value its kind takes; a file that is not there yet
/// is made with the edited rows alone, and the package reads every other row as its default.
pub fn set(schema: &Schema, data: &Path, defaults_ini: &Path, expected: Option<&str>, edits: &[RowEdit]) -> Result<SettingsView, Error> {
    let path = data.join(&schema.file);
    let _writing = store::WRITING.lock().expect("no writer panics holding the lock");
    let current = store::read(&path).map_err(write_error)?;
    if current.as_deref().map(store::identity).as_deref() != expected {
        return Err(invalid(format!("{} changed since Headstart read it, so nothing was written. The settings shown are now the file's", path.display())));
    }
    let mut values = Vec::with_capacity(edits.len());
    for e in edits {
        let row = schema
            .rows
            .iter()
            .find(|r| r.section == e.section && r.key == e.key)
            .ok_or_else(|| invalid(format!("the package lists no setting [{}] {}", e.section, e.key)))?;
        let value = match &e.value {
            Some(value) => row.kind.spelled(value).map_err(|why| invalid(format!("{} does not take \"{value}\": {why}", row.label)))?,
            None if row.follows_defaults => DEFAULT_WORD.to_string(),
            None => row.default.clone(),
        };
        values.push((row, value));
    }
    let changes: Vec<ini::Edit> =
        values.iter().map(|(row, value)| ini::Edit { section: &row.section, key: &row.key, value, insert_if_absent: true }).collect();
    let edited = ini::edit(current.as_deref().unwrap_or_default(), &changes).map_err(|why| invalid(format!("{}: {why}", path.display())))?;
    if current.as_deref() != Some(&edited[..]) {
        std::fs::create_dir_all(data).map_err(|e| Error::Io { what: format!("making {}", data.display()), source: e })?;
        store::write_checked(&path, current.as_deref(), &edited).map_err(write_error)?;
    }
    let defaults = store::read(defaults_ini).map_err(write_error)?;
    Ok(view_of(schema, &path, Some(&edited), defaults.as_deref()))
}

#[cfg(test)]
mod tests {
    use super::*;

    const LIST: &str = r#"{
      "schema": 1,
      "file": "CameraUnlock.ini",
      "rows": [
        {"section": "Network", "key": "UdpPort", "label": "Udp port", "help": "UDP port.", "kind": "int", "default": "4242",
         "follows_defaults": true, "live": false, "writable": false, "min": 1, "max": 65535},
        {"section": "General", "key": "FieldOfView", "label": "Field of view", "help": "Degrees: 40 to 110.", "kind": "float", "default": "70.0",
         "follows_defaults": false, "live": true, "writable": true, "min": 40, "max": 110},
        {"section": "General", "key": "Quality", "label": "Quality", "help": "", "kind": "enum", "default": "Automatic",
         "follows_defaults": false, "live": true, "writable": true, "choices": ["Automatic", "Low", "High"]},
        {"section": "General", "key": "Crosshair", "label": "Crosshair", "help": "", "kind": "bool", "default": "true",
         "follows_defaults": false, "live": true, "writable": true},
        {"section": "Hotkeys", "key": "CycleStyleKey", "label": "Cycle style key", "help": "", "kind": "hotkeys", "default": "F8",
         "follows_defaults": false, "live": false, "writable": true},
        {"section": "Voice", "key": "Microphone", "label": "Microphone", "help": "", "kind": "text", "default": "Default",
         "follows_defaults": false, "live": true, "writable": true}
      ]
    }"#;

    fn schema() -> Schema {
        Schema::parse(LIST, "settings.json").unwrap()
    }

    fn held(view: &SettingsView, key: &str) -> Held {
        view.rows.iter().find(|r| r.row.key == key).unwrap().held.clone()
    }

    fn edit(section: &str, key: &str, value: Option<&str>) -> RowEdit {
        RowEdit { section: section.into(), key: key.into(), value: value.map(str::to_string) }
    }

    #[test]
    fn reads_the_list_core_writes_and_refuses_one_it_cannot_show() {
        let s = schema();
        assert_eq!(s.file, "CameraUnlock.ini");
        assert_eq!(s.rows[0].kind, Kind::Int { min: 1, max: 65535 });
        assert_eq!(s.rows[2].kind, Kind::Enum { choices: vec!["Automatic".into(), "Low".into(), "High".into()] });
        let refused = |from: &str, to: &str, why: &str| {
            let e = Schema::parse(&LIST.replacen(from, to, 1), "settings.json").unwrap_err().to_string();
            assert!(e.contains(why), "{e}");
        };
        refused("\"schema\": 1", "\"schema\": 2", "is schema 2");
        refused("\"CameraUnlock.ini\"", "\"..\\\\CameraUnlock.ini\"", "is not an .ini file's name");
        refused("\"CameraUnlock.ini\"", "\"run.cmd\"", "is not an .ini file's name");
        refused("\"CameraUnlock.ini\"", "\"a:b.ini\"", "is not an .ini file's name");
        refused("[\"Automatic\", \"Low\", \"High\"]", "[\"Automatic\", \"Low\", \"low\"]", "lists the choice low twice");
        refused("\"key\": \"Crosshair\"", "\"key\": \"Cross hair\"", "is not a name a settings file takes");
        refused("\"kind\": \"float\"", "\"kind\": \"colour\"", "which this Headstart does not know");
        refused("\"default\": \"70.0\"", "\"default\": \"120\"", "its default \"120\" is not a value it takes");
        refused("\"key\": \"Quality\"", "\"key\": \"fieldofview\"", "is listed twice");
        refused("\"min\": 40, \"max\": 110", "\"min\": 40", "has no min and max");
        refused("\"choices\": [\"Automatic\", \"Low\", \"High\"]", "\"choices\": []", "is an enum with no choices");
        refused("\"key\": \"Crosshair\"", "\"key\": \"Cross=hair\"", "is not a name a settings file takes");
        refused("\"live\": false, \"writable\": false,", "\"live\": false, \"writable\": false, \"later\": 1,", "does not parse");
    }

    #[test]
    fn shows_each_row_as_the_file_holds_it() {
        let tmp = tempfile::tempdir().unwrap();
        let defaults = tmp.path().join("Defaults.ini");
        let none = view(&schema(), tmp.path(), &defaults).unwrap();
        assert_eq!((none.identity.clone(), none.not_edited.clone()), (None, None));
        assert!(none.rows.iter().all(|r| r.held == Held::Missing));

        let text = "; Head tracking settings.\n[Network]\nUdpPort=default\n[General]\nFieldOfView=80.0\nquality=low\nCrosshair=maybe\n";
        std::fs::write(tmp.path().join("CameraUnlock.ini"), text).unwrap();
        std::fs::write(&defaults, "[Network]\nUdpPort=5000\n[General]\nFieldOfView=100\n").unwrap();
        let v = view(&schema(), tmp.path(), &defaults).unwrap();
        assert_eq!(v.identity, Some(store::identity(text.as_bytes())));
        assert_eq!(held(&v, "UdpPort"), Held::Default);
        assert_eq!(held(&v, "FieldOfView"), Held::Set { text: "80.0".into() });
        assert_eq!(held(&v, "Quality"), Held::Set { text: "Low".into() });
        assert_eq!(held(&v, "Crosshair"), Held::Invalid { text: "maybe".into(), reason: "expected true or false".into() });
        assert_eq!(held(&v, "Microphone"), Held::Missing);
        let fallback = |key: &str| v.rows.iter().find(|r| r.row.key == key).unwrap().fallback.clone();
        assert_eq!(fallback("UdpPort"), "5000", "a row that follows Defaults.ini has its value");
        assert_eq!(fallback("FieldOfView"), "70.0", "a row that does not follow Defaults.ini keeps its own default");
        assert_eq!(none.rows[0].fallback, "4242");

        std::fs::write(tmp.path().join("CameraUnlock.ini"), "[General]\nQuality=default\n[Voice]\nMicrophone=default\n").unwrap();
        let v = view(&schema(), tmp.path(), &defaults).unwrap();
        assert_eq!(held(&v, "Quality"), Held::Default);
        assert_eq!(held(&v, "Microphone"), Held::Set { text: "default".into() }, "a microphone may be called default");
    }

    #[test]
    fn a_float_takes_its_bounds_as_the_list_gives_them() {
        let list = LIST.replacen("\"min\": 40, \"max\": 110", "\"min\": 0.1, \"max\": 110", 1).replacen("\"default\": \"70.0\"", "\"default\": \"0.1\"", 1);
        let s = Schema::parse(&list, "settings.json").unwrap();
        let fov = &s.rows[1];
        assert_eq!(fov.default, "0.1");
        assert_eq!(fov.kind.spelled("0.1"), Ok("0.1".to_string()));
        assert_eq!(fov.kind.spelled("110"), Ok("110.0".to_string()));
        assert_eq!(fov.kind.spelled("0.09"), Err("expected a number from 0.1 to 110".to_string()));
        assert_eq!(fov.kind.spelled("110.5"), Err("expected a number from 0.1 to 110".to_string()));
        assert!(fov.kind.spelled("wide").is_err());
    }

    /// zomboid-settings.json is a copy of project-zomboid-headtracking's
    /// config/cameraunlock-settings.json, as cameraunlock-core wrote it at d439b0755.
    #[test]
    fn reads_the_list_project_zomboid_s_package_ships() {
        let text = std::fs::read_to_string(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/fixtures/package/zomboid-settings.json")).unwrap();
        let s = Schema::parse(&text, "zomboid-settings.json").unwrap();
        assert_eq!((s.file.as_str(), s.rows.len()), ("CameraUnlock.ini", 172));
        let row = |key: &str| s.rows.iter().find(|r| r.key == key).unwrap();
        assert_eq!(row("FieldOfView").kind, Kind::Float { min: 40.0, max: 110.0 });
        assert!(row("UdpPort").follows_defaults && !row("UdpPort").live);
        // A float with no upper bound comes with the largest float as its max, which as a
        // double is above f32::MAX.
        assert_eq!(row("CollisionMargin").kind.spelled("0.5"), Ok("0.5".to_string()));
        assert!(row("CollisionMargin").kind.spelled("1e39").is_err());
        let tmp = tempfile::tempdir().unwrap();
        let v = view(&s, tmp.path(), &tmp.path().join("Defaults.ini")).unwrap();
        assert!(v.rows.iter().all(|r| r.fallback == r.row.default));
    }

    #[test]
    fn the_page_gets_each_row_flat_with_its_kind() {
        let tmp = tempfile::tempdir().unwrap();
        let v = serde_json::to_value(view(&schema(), tmp.path(), &tmp.path().join("Defaults.ini")).unwrap()).unwrap();
        assert_eq!(v["notEdited"], serde_json::Value::Null);
        assert_eq!(
            v["rows"][0],
            serde_json::json!({"section": "Network", "key": "UdpPort", "label": "Udp port", "help": "UDP port.", "kind": "int", "min": 1, "max": 65535,
                "default": "4242", "followsDefaults": true, "live": false, "held": {"state": "missing"}, "fallback": "4242"})
        );
        assert_eq!(v["rows"][2]["kind"], "enum");
        assert_eq!(v["rows"][2]["choices"], serde_json::json!(["Automatic", "Low", "High"]));
        assert_eq!(v["rows"][4]["kind"], "hotkeys");
    }

    #[test]
    fn writes_only_the_edited_rows_and_keeps_the_rest_of_the_file() {
        let tmp = tempfile::tempdir().unwrap();
        let data = tmp.path().join("ProjectZomboid64");
        let s = schema();
        // No file yet: the folder and the file are made with the one row.
        let defaults = tmp.path().join("Defaults.ini");
        let v = set(&s, &data, &defaults, None, &[edit("General", "FieldOfView", Some("90"))]).unwrap();
        assert_eq!(std::fs::read_to_string(data.join("CameraUnlock.ini")).unwrap(), "[General]\r\nFieldOfView=90.0\r\n");
        assert_eq!(held(&v, "FieldOfView"), Held::Set { text: "90.0".into() });

        let text = "; Settings.\n[Network]\n; The port.\nUdpPort=5000\n\n[General]\nFieldOfView=90.0\nQuality=High\n";
        std::fs::write(data.join("CameraUnlock.ini"), text).unwrap();
        let id = store::identity(text.as_bytes());
        let v = set(
            &s,
            &data,
            &defaults,
            Some(&id),
            &[
                edit("Network", "UdpPort", None),
                edit("General", "FieldOfView", None),
                edit("General", "Quality", Some("low")),
                edit("Hotkeys", "CycleStyleKey", Some("ctrl+f8, End")),
                edit("Voice", "Microphone", Some("USB Mic")),
            ],
        )
        .unwrap();
        assert_eq!(
            std::fs::read_to_string(data.join("CameraUnlock.ini")).unwrap(),
            "; Settings.\n[Network]\n; The port.\nUdpPort=default\n\n[General]\nFieldOfView=70.0\nQuality=Low\n\n[Hotkeys]\nCycleStyleKey=Ctrl+F8, End\n\n[Voice]\nMicrophone=USB Mic\n"
        );
        assert_eq!(held(&v, "UdpPort"), Held::Default);
        assert_eq!(v.identity, Some(store::identity(&std::fs::read(data.join("CameraUnlock.ini")).unwrap())));
    }

    #[test]
    fn refuses_a_value_the_row_does_not_take_a_row_not_listed_and_a_file_that_changed() {
        let tmp = tempfile::tempdir().unwrap();
        let s = schema();
        let refused = |edits: &[RowEdit], expected: Option<&str>, why: &str| {
            let e = set(&s, tmp.path(), &tmp.path().join("Defaults.ini"), expected, edits).unwrap_err().to_string();
            assert!(e.contains(why), "{e}");
            assert!(!tmp.path().join("CameraUnlock.ini").exists(), "a refused edit wrote the file");
        };
        refused(&[edit("General", "FieldOfView", Some("120"))], None, "Field of view does not take \"120\": expected a number from 40 to 110");
        refused(&[edit("General", "Quality", Some("Ultra"))], None, "expected one of Automatic, Low, High");
        refused(&[edit("General", "FieldOfView", Some("default"))], None, "does not take \"default\"");
        refused(&[edit("General", "Gamma", Some("1"))], None, "the package lists no setting [General] Gamma");
        refused(&[edit("Voice", "Microphone", Some("a\nb"))], None, "a control byte");
        refused(&[edit("General", "Crosshair", Some("false"))], Some("f00d"), "changed since Headstart read it");
    }
}
