// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Defaults.ini on disk, as the Settings view reads and edits it: what it holds row by row,
//! and edits written only over the bytes the view last read, which it hands back as their
//! SHA-256. Headstart never deletes Defaults.ini or regenerates it, and leaves a file it cannot
//! edit (UTF-16, a NUL byte, a newer format) as it is.

use std::path::Path;

use serde::{Deserialize, Serialize};

use super::codec::{AimMode, Binding, HotkeyKey, TrackingMode};
use super::defaults::{
    edit_defaults, group, help, keys, new_defaults, read_defaults, DefaultsChange, DefaultsEditError, DefaultsStatus,
    GlobalValue, Group, KeyView, RowCodec, RowRead, GLOBAL_ROWS,
};
use super::keys::{KEYS, MODIFIERS};
use super::store::{self, WriteError};

const CHANGED_MESSAGE: &str = "Defaults.ini changed since Headstart read it, so nothing was written.";

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum DefaultsState {
    /// No file: every game uses the built-in values.
    Absent { path: String, rows: Vec<RowView>, keys: Vec<KeyView> },
    /// Opening the file failed.
    Unopenable { path: String, reason: String },
    Present {
        path: String,
        /// The SHA-256 of the bytes read, in lower-case hex. A write takes it back and is
        /// refused when the file no longer holds those bytes.
        identity: String,
        /// Why Headstart does not edit the file, when it does not.
        not_edited: Option<String>,
        rows: Vec<RowView>,
        keys: Vec<KeyView>,
    },
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RowView {
    pub id: &'static str,
    pub section: &'static str,
    pub key: &'static str,
    pub codec: CodecView,
    pub built_in: &'static str,
    /// The comment the file gives the row.
    pub help: &'static str,
    pub group: Group,
    /// None when the file is absent or unreadable: every game uses the built-in.
    pub read: Option<RowReadView>,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum CodecView {
    Bool,
    Int { min: i32, max: i32 },
    Float { min: f32, max: f32 },
    Hotkeys,
    Players,
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum RowReadView {
    Missing,
    Accepted {
        line: usize,
        text: String,
        value: ValueJson,
    },
    /// Games use `built_in` instead of `text`.
    Refused {
        line: usize,
        text: String,
        reason: String,
        built_in: &'static str,
    },
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "kind", content = "value", rename_all = "camelCase")]
pub enum ValueJson {
    Bool(bool),
    Int(i32),
    Float(f32),
    Hotkeys(Vec<BindingJson>),
    Players(Vec<u8>),
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct BindingJson {
    /// Any of `Ctrl`, `Shift` and `Alt`.
    pub modifiers: Vec<String>,
    /// A key name as data/keys.json spells it.
    pub key: String,
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "kind", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum RowEdit {
    /// Any global row but the two tracking-mode rows.
    Set { id: String, value: ValueJson },
    /// `both`, `rotation` or `position`, written as both mode rows.
    TrackingMode { mode: String },
    /// `sightsLocked`, `freeLookMarker`, `trueFreeLook` or `stockSights`, written as all three
    /// aim mode rows.
    AimMode { mode: String },
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "camelCase", rename_all_fields = "camelCase")]
pub enum Done {
    Written,
    /// The file no longer held the bytes the view read. Nothing was written.
    Changed {
        message: String,
    },
    /// Nothing was written, for this reason.
    Refused {
        message: String,
    },
    Failed {
        message: String,
    },
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DefaultsReport {
    pub outcome: Done,
    /// Read again after the write.
    pub state: DefaultsState,
}

pub fn state(path: &Path) -> DefaultsState {
    let shown = path.display().to_string();
    match store::read(path) {
        Ok(Some(bytes)) => present(shown, &bytes),
        Ok(None) => DefaultsState::Absent { path: shown, rows: rows(None), keys: keys() },
        Err(e) => DefaultsState::Unopenable { path: shown, reason: e.to_string() },
    }
}

fn present(path: String, bytes: &[u8]) -> DefaultsState {
    let read = read_defaults(bytes);
    let not_edited = match read.status {
        DefaultsStatus::Readable => None,
        DefaultsStatus::NewerFormat(format) => Some(DefaultsEditError::NewerFormat(format).to_string()),
        unreadable => Some(
            DefaultsEditError::Unreadable(unreadable.unreadable_reason().expect("UTF-16 and NUL have a reason"))
                .to_string(),
        ),
    };
    DefaultsState::Present {
        path,
        identity: store::identity(bytes),
        not_edited,
        rows: rows((!read.rows.is_empty()).then_some(&read.rows[..])),
        keys: keys(),
    }
}

pub(super) fn codec_view(codec: RowCodec) -> CodecView {
    match codec {
        RowCodec::Bool => CodecView::Bool,
        RowCodec::Int { min, max } => CodecView::Int { min, max },
        RowCodec::Float { min, max } => CodecView::Float { min, max },
        RowCodec::Hotkeys => CodecView::Hotkeys,
        RowCodec::Players => CodecView::Players,
    }
}

fn rows(reads: Option<&[RowRead]>) -> Vec<RowView> {
    GLOBAL_ROWS
        .iter()
        .enumerate()
        .map(|(i, row)| {
            RowView {
                id: row.id,
                section: row.section,
                key: row.key,
                codec: codec_view(row.codec),
                built_in: row.built_in,
                help: help(row.id),
                group: group(row.id),
                read: reads.map(|reads| read_view(&reads[i])),
            }
        })
        .collect()
}

pub(super) fn text(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

fn read_view(read: &RowRead) -> RowReadView {
    match read {
        RowRead::Missing => RowReadView::Missing,
        RowRead::Accepted { line, text: t, value } => {
            RowReadView::Accepted { line: *line, text: text(t), value: value_json(value) }
        }
        RowRead::Refused { line, text: t, reason, built_in, .. } => {
            RowReadView::Refused { line: *line, text: text(t), reason: reason.clone(), built_in }
        }
    }
}

/// A value `defaults::accept` read, which never holds a key code.
pub(super) fn value_json(value: &GlobalValue) -> ValueJson {
    match value {
        GlobalValue::Bool(on) => ValueJson::Bool(*on),
        GlobalValue::Int(n) => ValueJson::Int(*n),
        GlobalValue::Float(x) => ValueJson::Float(*x),
        GlobalValue::Hotkeys(bindings) => ValueJson::Hotkeys(
            bindings
                .iter()
                .map(|binding| BindingJson {
                    modifiers: MODIFIERS
                        .iter()
                        .enumerate()
                        .filter(|(i, _)| binding.modifiers & (1 << i) != 0)
                        .map(|(_, m)| m.to_string())
                        .collect(),
                    key: match binding.key {
                        HotkeyKey::Named(index) => KEYS[index].name.to_string(),
                        HotkeyKey::Code(code) => unreachable!("accept refuses a key code such as {code:#04X}"),
                    },
                })
                .collect(),
        ),
        GlobalValue::Players(players) => ValueJson::Players(players.clone()),
    }
}

fn binding(json: &BindingJson) -> Result<Binding, String> {
    let mut modifiers = 0u8;
    for name in &json.modifiers {
        let bit =
            1 << MODIFIERS.iter().position(|m| m == name).ok_or_else(|| format!("{name} is not Ctrl, Shift or Alt"))?;
        if modifiers & bit != 0 {
            return Err(format!("{name} is given twice in one binding"));
        }
        modifiers |= bit;
    }
    let index =
        KEYS.iter().position(|k| k.name == json.key).ok_or_else(|| format!("{} is not a key name", json.key))?;
    Ok(Binding { modifiers, key: HotkeyKey::Named(index) })
}

pub(super) fn global_value(id: &str, value: &ValueJson) -> Result<GlobalValue, String> {
    Ok(match value {
        ValueJson::Bool(on) => GlobalValue::Bool(*on),
        ValueJson::Int(n) => GlobalValue::Int(*n),
        ValueJson::Float(x) => GlobalValue::Float(*x),
        ValueJson::Hotkeys(list) => GlobalValue::Hotkeys(
            list.iter()
                .map(binding)
                .collect::<Result<_, _>>()
                .map_err(|problem| format!("{id} is not written: {problem}"))?,
        ),
        ValueJson::Players(players) => GlobalValue::Players(players.clone()),
    })
}

pub(super) fn tracking_mode(mode: &str) -> Result<TrackingMode, String> {
    TrackingMode::ALL
        .into_iter()
        .find(|m| m.name() == mode)
        .ok_or_else(|| format!("{mode} is not a tracking mode: both, rotation or position"))
}

pub(super) fn aim_mode(mode: &str) -> Result<AimMode, String> {
    AimMode::ALL
        .into_iter()
        .find(|m| m.name() == mode)
        .ok_or_else(|| format!("{mode} is not an aim mode: sightsLocked, freeLookMarker, trueFreeLook or stockSights"))
}

fn change(edit: &RowEdit) -> Result<DefaultsChange<'_>, String> {
    match edit {
        RowEdit::Set { id, value } => Ok(DefaultsChange::Set { id, value: global_value(id, value)? }),
        RowEdit::TrackingMode { mode } => tracking_mode(mode).map(DefaultsChange::TrackingMode),
        RowEdit::AimMode { mode } => aim_mode(mode).map(DefaultsChange::AimMode),
    }
}

/// Writes `edits` into Defaults.ini at `path` when it still holds the bytes whose SHA-256 is
/// `expected` (`None`: when there is no file, which is then created with the edits), and
/// reads it again.
pub fn set_rows(path: &Path, expected: Option<&str>, edits: &[RowEdit]) -> DefaultsReport {
    let outcome = {
        let _writing = store::WRITING.lock().expect("no writer panics holding the lock");
        write(path, expected, edits)
    };
    DefaultsReport { outcome, state: state(path) }
}

fn write(path: &Path, expected: Option<&str>, edits: &[RowEdit]) -> Done {
    let changes = match edits.iter().map(change).collect::<Result<Vec<_>, _>>() {
        Ok(changes) => changes,
        Err(message) => return Done::Refused { message },
    };
    let current = match store::read(path) {
        Ok(current) => current,
        Err(e) => return Done::Failed { message: e.to_string() },
    };
    if current.as_deref().map(store::identity).as_deref() != expected {
        return Done::Changed { message: CHANGED_MESSAGE.to_string() };
    }
    let edited = match &current {
        None => new_defaults(&changes),
        Some(bytes) => edit_defaults(bytes, &changes),
    };
    let edited = match edited {
        Ok(edited) => edited,
        Err(e) => return Done::Refused { message: e.to_string() },
    };
    if current.as_deref() == Some(&edited[..]) {
        return Done::Written;
    }
    if current.is_none() {
        let folder = path.parent().expect("Defaults.ini is in a folder");
        if let Err(e) = std::fs::create_dir_all(folder) {
            return Done::Failed { message: format!("{} could not be created: {e}", folder.display()) };
        }
    }
    match store::write_checked(path, current.as_deref(), &edited) {
        Ok(()) => Done::Written,
        Err(WriteError::Changed) => Done::Changed { message: CHANGED_MESSAGE.to_string() },
        Err(e) => Done::Failed { message: format!("Defaults.ini was not written: {e}") },
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn identity_of(state: &DefaultsState) -> Option<String> {
        match state {
            DefaultsState::Present { identity, .. } => Some(identity.clone()),
            _ => None,
        }
    }

    #[test]
    fn creates_then_edits_only_over_the_bytes_it_read() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("CameraUnlock").join("Defaults.ini");
        assert!(matches!(state(&path), DefaultsState::Absent { .. }));

        let report = set_rows(&path, None, &[RowEdit::AimMode { mode: "trueFreeLook".into() }]);
        assert_eq!(report.outcome, Done::Written);
        let first = identity_of(&report.state).expect("the file now exists");

        let stale =
            set_rows(&path, None, &[RowEdit::Set { id: "RemoteSmoothing".into(), value: ValueJson::Float(0.5) }]);
        assert_eq!(stale.outcome, Done::Changed { message: CHANGED_MESSAGE.into() });

        let report = set_rows(
            &path,
            Some(&first),
            &[RowEdit::Set { id: "RemoteSmoothing".into(), value: ValueJson::Float(0.5) }],
        );
        assert_eq!(report.outcome, Done::Written);
        let DefaultsState::Present { rows, not_edited: None, .. } = report.state else { panic!("{:?}", report.state) };
        let row = |id: &str| rows.iter().find(|r| r.id == id).unwrap().read.clone().unwrap();
        assert!(matches!(row("RemoteSmoothing"), RowReadView::Accepted { value: ValueJson::Float(x), .. } if x == 0.5));
        assert!(matches!(row("TrueFreeLook"), RowReadView::Accepted { value: ValueJson::Bool(true), .. }));
        assert!(matches!(row("FreeLookMarker"), RowReadView::Accepted { value: ValueJson::Bool(false), .. }));
        assert_eq!(row("UdpPort"), RowReadView::Missing);
    }

    #[test]
    fn a_value_the_backends_refuse_is_not_written() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("Defaults.ini");
        let report =
            set_rows(&path, None, &[RowEdit::Set { id: "RemoteSmoothing".into(), value: ValueJson::Float(1.5) }]);
        assert!(matches!(report.outcome, Done::Refused { .. }), "{:?}", report.outcome);
        let report = set_rows(
            &path,
            None,
            &[RowEdit::Set {
                id: "ToggleKey".into(),
                value: ValueJson::Hotkeys(vec![BindingJson {
                    modifiers: vec!["Ctrl".into()],
                    key: "LeftShift".into(),
                }]),
            }],
        );
        assert!(matches!(report.outcome, Done::Refused { .. }), "{:?}", report.outcome);
        assert!(!path.exists());
    }

    #[test]
    fn an_unreadable_file_is_shown_and_not_edited() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("Defaults.ini");
        std::fs::write(&path, b"\xFF\xFE[\x00").unwrap();
        let DefaultsState::Present { identity, not_edited: Some(why), .. } = state(&path) else { panic!() };
        assert_eq!(why, "Defaults.ini is not edited: it is saved as UTF-16; save it as ANSI or UTF-8");
        let report = set_rows(&path, Some(&identity), &[RowEdit::TrackingMode { mode: "both".into() }]);
        assert!(matches!(report.outcome, Done::Refused { .. }));
        assert_eq!(std::fs::read(&path).unwrap(), b"\xFF\xFE[\x00");
    }
}
