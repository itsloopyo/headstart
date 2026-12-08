// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Runs the reader, editor and codecs against cameraunlock-core's shared fixtures, read from
//! the `cameraunlock-core` submodule, as data/fixtures/canonical-ini/README.md describes.
//! Each test collects every failing case before it fails, so one run names them all.

use super::codec::{self, Binding, FloatCodec, IntCodec, TrackingMode};
use super::defaults::{self, DefaultsChange, DefaultsStatus, RowCodec, RowRead, GLOBAL_ROWS};
use super::game;
use super::ini::{self, CanonicalIni, Diagnostic, Edit, EditError, KeyValue, ReadStatus, Refusal};
use super::keys::{KEYS, MODIFIERS, MODIFIER_KEYS};
use serde_json::Value;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

fn core_data() -> PathBuf {
    let data = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../cameraunlock-core/data");
    assert!(
        data.join("fixtures/canonical-ini/README.md").is_file(),
        "{} is missing: run `git submodule update --init cameraunlock-core`",
        data.display()
    );
    data
}

pub(super) fn fixtures(kind: &str) -> PathBuf {
    core_data().join("fixtures/canonical-ini").join(kind)
}

fn read(path: &Path) -> Vec<u8> {
    std::fs::read(path).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
}

fn read_json(path: &Path) -> Value {
    serde_json::from_slice(&read(path)).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
}

fn case_dirs(dir: &Path) -> Vec<PathBuf> {
    let mut dirs: Vec<PathBuf> = std::fs::read_dir(dir)
        .unwrap_or_else(|e| panic!("{}: {e}", dir.display()))
        .map(|entry| entry.unwrap().path())
        .filter(|path| path.is_dir())
        .collect();
    dirs.sort();
    assert!(!dirs.is_empty(), "no cases under {}", dir.display());
    dirs
}

fn name(dir: &Path) -> String {
    dir.file_name().unwrap().to_string_lossy().into_owned()
}

/// The TSV lines that are not notes: not empty and not starting '#'.
fn tsv_lines(path: &Path) -> Vec<String> {
    let text = String::from_utf8(read(path)).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
    text.split('\n').filter(|line| !line.is_empty() && !line.starts_with('#')).map(str::to_string).collect()
}

fn unescape(field: &str) -> Vec<u8> {
    let bytes = field.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < bytes.len() {
        match (bytes[i], bytes.get(i + 1)) {
            (b'\\', Some(b'\\')) => {
                out.push(b'\\');
                i += 2;
            }
            (b'\\', Some(b'x')) if i + 3 < bytes.len() => {
                let hex = std::str::from_utf8(&bytes[i + 2..i + 4]).unwrap();
                out.push(u8::from_str_radix(hex, 16).unwrap_or_else(|e| panic!("bad escape in '{field}': {e}")));
                i += 4;
            }
            (b'\\', _) => panic!("bad escape in fixture field '{field}'"),
            (b, _) => {
                out.push(b);
                i += 1;
            }
        }
    }
    out
}

fn unescape_text(field: &str) -> String {
    String::from_utf8(unescape(field)).unwrap_or_else(|e| panic!("fixture field '{field}' is not UTF-8: {e}"))
}

fn escape(bytes: &[u8]) -> String {
    bytes
        .iter()
        .map(|&b| match b {
            b'\\' => "\\\\".to_string(),
            0x20..=0x7E => (b as char).to_string(),
            _ => format!("\\x{b:02X}"),
        })
        .collect()
}

fn line_list(lines: &[usize]) -> String {
    if lines.is_empty() {
        return "-".to_string();
    }
    lines.iter().map(usize::to_string).collect::<Vec<_>>().join(",")
}

fn assert_no_failures(what: &str, failures: Vec<String>) {
    assert!(failures.is_empty(), "{} {what} failed:\n{}", failures.len(), failures.join("\n"));
}

fn reader_rows(input: &[u8]) -> Vec<String> {
    let doc = ini::parse(input);
    let status = match doc.status {
        ReadStatus::Readable => "status\tReadable".to_string(),
        ReadStatus::Utf16 => "status\tUtf16".to_string(),
        ReadStatus::NulByte { line } => format!("status\tNulByte\t{line}"),
    };
    let mut rows = vec![status, format!("format\t{}", doc.format), format!("stamp\t{}", doc.stamped)];
    let mut keys: Vec<(usize, String)> = doc
        .sections
        .iter()
        .flat_map(|section| {
            section.values.iter().map(move |v| {
                let row = format!(
                    "key\t{}\t{}\t{}\t{}\t{}",
                    escape(&section.name),
                    escape(&v.key),
                    escape(&v.value),
                    v.line,
                    line_list(&v.earlier_lines)
                );
                (v.line, row)
            })
        })
        .collect();
    keys.sort();
    rows.extend(keys.into_iter().map(|(_, row)| row));
    rows.extend(doc.diagnostics.iter().map(|d| format!("diagnostic\t{:?}\t{}", d.kind, line_list(&d.lines))));
    rows
}

#[test]
fn reader_cases() {
    let mut failures = Vec::new();
    for dir in case_dirs(&fixtures("reader")) {
        let input = read(&dir.join("input.ini"));
        let expected = tsv_lines(&dir.join("expected.tsv"));
        let actual = reader_rows(&input);
        if actual != expected {
            failures.push(format!(
                "{}:\n  expected:\n    {}\n  actual:\n    {}",
                name(&dir),
                expected.join("\n    "),
                actual.join("\n    ")
            ));
        }
        let doc = ini::parse(&input);
        if doc.status == ReadStatus::Readable && doc.stamped != doc.find_section(ini::STAMP_SECTION).is_some() {
            failures
                .push(format!("{}: the stamp is not exactly a [CameraUnlock] section the reader opens", name(&dir)));
        }
    }
    assert_no_failures("reader cases", failures);
}

struct OwnedEdit {
    section: String,
    key: String,
    value: String,
    insert_if_absent: bool,
}

impl OwnedEdit {
    fn edit(&self) -> Edit<'_> {
        Edit { section: &self.section, key: &self.key, value: &self.value, insert_if_absent: self.insert_if_absent }
    }
}

struct EditorCase {
    name: String,
    input: Vec<u8>,
    edits: Vec<OwnedEdit>,
    rejected: Vec<OwnedEdit>,
    /// The refusal's name, section, key and lines.
    refused: Option<(String, String, String, Vec<usize>)>,
}

/// None for a case holding a first-occurrence directive, which serves REFramework's
/// GetPrivateProfile editing and not the canonical occurrence rule.
fn load_editor_case(dir: &Path) -> Option<EditorCase> {
    let input_path = dir.join("input.ini");
    let mut case = EditorCase {
        name: name(dir),
        input: if input_path.exists() { read(&input_path) } else { Vec::new() },
        edits: Vec::new(),
        rejected: Vec::new(),
        refused: None,
    };
    for line in tsv_lines(&dir.join("case.tsv")) {
        let directive = line.split('\t').next().unwrap();
        match directive {
            "set_first" | "set_or_insert_first" => return None,
            "set" | "set_or_insert" | "rejects" => {
                let f: Vec<&str> = line.splitn(4, '\t').collect();
                assert_eq!(f.len(), 4, "{}: malformed edit: {line}", case.name);
                let edit = OwnedEdit {
                    section: unescape_text(f[1]),
                    key: unescape_text(f[2]),
                    value: unescape_text(f[3]),
                    insert_if_absent: directive != "set",
                };
                if directive == "rejects" {
                    case.rejected.push(edit);
                } else {
                    case.edits.push(edit);
                }
            }
            "refused" => {
                let f: Vec<&str> = line.splitn(5, '\t').collect();
                assert_eq!(f.len(), 5, "{}: malformed refusal: {line}", case.name);
                let lines =
                    if f[4] == "-" { Vec::new() } else { f[4].split(',').map(|n| n.parse().unwrap()).collect() };
                case.refused = Some((f[1].to_string(), unescape_text(f[2]), unescape_text(f[3]), lines));
            }
            other => panic!("{}: unknown directive '{other}'", case.name),
        }
    }
    Some(case)
}

fn render_refusal(refusal: &Refusal) -> (String, String, String, Vec<usize>) {
    match refusal {
        Refusal::Utf16 => ("Utf16".into(), String::new(), String::new(), Vec::new()),
        Refusal::NulByte { line } => ("NulByte".into(), String::new(), String::new(), vec![*line]),
        Refusal::KeyNotFound { section, key } => ("KeyNotFound".into(), section.clone(), key.clone(), Vec::new()),
    }
}

/// Each line with its ending, split as the reader splits them, after a UTF-8 mark.
fn lines_with_endings(bytes: &[u8]) -> Vec<&[u8]> {
    let mut lines = Vec::new();
    let mut pos = if bytes.starts_with(b"\xEF\xBB\xBF") { 3 } else { 0 };
    while pos < bytes.len() {
        let mut end = bytes[pos..].iter().position(|&b| b == b'\r' || b == b'\n').map_or(bytes.len(), |i| pos + i);
        if end < bytes.len() {
            end += if bytes[end] == b'\r' && bytes.get(end + 1) == Some(&b'\n') { 2 } else { 1 };
        }
        lines.push(&bytes[pos..end]);
        pos = end;
    }
    lines
}

fn without_ending(line: &[u8]) -> &[u8] {
    let end = line.iter().rposition(|&b| b != b'\r' && b != b'\n').map_or(0, |i| i + 1);
    &line[..end]
}

/// An unterminated last line gains the ending that joins new text onto it.
fn kept(after: &[u8], before: &[u8]) -> bool {
    after == before || (without_ending(before) == before && without_ending(after) == before)
}

fn trim(bytes: &[u8]) -> &[u8] {
    let begin = bytes.iter().position(|&b| b != b' ' && b != b'\t').unwrap_or(bytes.len());
    let end = bytes.iter().rposition(|&b| b != b' ' && b != b'\t').map_or(begin, |i| i + 1);
    &bytes[begin..end]
}

/// The edit a changed key line holds, and the line's value.
fn edit_on_line<'a>(edits: &'a [OwnedEdit], line: &[u8]) -> Option<(usize, &'a OwnedEdit, Vec<u8>)> {
    let content = trim(without_ending(line));
    if content.is_empty() || matches!(content[0], b'[' | b';' | b'#') {
        return None;
    }
    let equals = content.iter().position(|&b| b == b'=')?;
    let key = trim(&content[..equals]);
    let value = trim(&content[equals + 1..]).to_vec();
    edits.iter().enumerate().find(|(_, e)| key.eq_ignore_ascii_case(e.key.as_bytes())).map(|(i, e)| (i, e, value))
}

fn edited(edits: &[OwnedEdit], section: &[u8], key: &[u8]) -> bool {
    edits
        .iter()
        .any(|e| section.eq_ignore_ascii_case(e.section.as_bytes()) && key.eq_ignore_ascii_case(e.key.as_bytes()))
}

/// `CanonicalIni::find` on bytes, for names read from a document that need not be UTF-8.
fn find<'a>(doc: &'a CanonicalIni, section: &[u8], key: &[u8]) -> Option<&'a KeyValue> {
    doc.sections
        .iter()
        .find(|s| s.name.eq_ignore_ascii_case(section))?
        .values
        .iter()
        .find(|v| v.key.eq_ignore_ascii_case(key))
}

/// The README's read-back of a successful edit: unedited lines keep their bytes, in order;
/// every changed line is an edit's key with its new value or a new section's header or
/// blank line; unedited keys read as before; edited keys read their new values from the
/// lines the batch changed; and the diagnostics differ only on edited lines.
fn read_back(case: &EditorCase, output: &[u8]) -> Vec<String> {
    let mut problems = Vec::new();
    let before = ini::parse(&case.input);
    let after = ini::parse(output);
    if before.status != ReadStatus::Readable || after.status != ReadStatus::Readable {
        return vec!["a document is unreadable".into()];
    }

    let replaced: BTreeSet<usize> =
        case.edits.iter().filter_map(|e| before.find(&e.section, &e.key)).map(|v| v.line).collect();
    let b = lines_with_endings(&case.input);
    let a = lines_with_endings(output);
    let mut moved: BTreeMap<usize, usize> = BTreeMap::new();
    let mut changed: BTreeSet<usize> = BTreeSet::new();
    let mut j = 0;
    for (i, line) in a.iter().enumerate() {
        if j < b.len() && replaced.contains(&(j + 1)) {
            moved.insert(j + 1, i + 1);
            changed.insert(i + 1);
            j += 1;
        } else if j < b.len() && kept(line, b[j]) {
            moved.insert(j + 1, i + 1);
            j += 1;
        } else {
            changed.insert(i + 1);
        }
    }
    if j != b.len() {
        problems.push("a line the batch did not replace is not kept, in order".into());
    }

    let mut held = vec![0usize; case.edits.len()];
    let mut shaped = true;
    for &number in &changed {
        let line = a[number - 1];
        if let Some((index, edit, value)) = edit_on_line(&case.edits, line) {
            shaped &= value == edit.value.as_bytes();
            held[index] += 1;
            continue;
        }
        let content = trim(without_ending(line));
        let header = case.edits.iter().any(|e| content == format!("[{}]", e.section).as_bytes());
        shaped &= content.is_empty() || header;
    }
    shaped &= held.iter().all(|&n| n == 1);
    if !shaped {
        problems.push(
            "a changed line is not one edit's key with its new value, or a new section's header or blank line".into(),
        );
    }

    let unedited_before =
        before.sections.iter().all(|section| {
            section.values.iter().filter(|v| !edited(&case.edits, &section.name, &v.key)).all(|v| {
                find(&after, &section.name, &v.key).is_some_and(|now| now.key == v.key && now.value == v.value)
            })
        });
    let nothing_new = after.sections.iter().all(|section| {
        section
            .values
            .iter()
            .all(|v| edited(&case.edits, &section.name, &v.key) || find(&before, &section.name, &v.key).is_some())
    });
    if !unedited_before || !nothing_new {
        problems.push("a key the batch did not edit does not read as before".into());
    }

    let reads = case.edits.iter().all(|e| {
        after.find(&e.section, &e.key).is_some_and(|v| v.value == e.value.as_bytes() && changed.contains(&v.line))
    });
    if !reads {
        problems.push("an edited key does not read its new value from the line the batch changed".into());
    }

    let touches = |d: &Diagnostic, lines: &BTreeSet<usize>| d.lines.iter().any(|l| lines.contains(l));
    let kept_before: Vec<Diagnostic> = before
        .diagnostics
        .iter()
        .filter(|d| !touches(d, &replaced))
        .map(|d| Diagnostic { lines: d.lines.iter().map(|l| moved[l]).collect(), ..d.clone() })
        .collect();
    let kept_after: Vec<Diagnostic> = after.diagnostics.iter().filter(|d| !touches(d, &changed)).cloned().collect();
    if kept_before != kept_after {
        problems.push("the diagnostics differ on a line the batch did not edit".into());
    }
    problems
}

#[test]
fn editor_cases() {
    let mut failures = Vec::new();
    let mut ran = 0;
    for dir in case_dirs(&fixtures("editor")) {
        let Some(case) = load_editor_case(&dir) else {
            continue;
        };
        ran += 1;
        for rejected in &case.rejected {
            if !matches!(ini::edit(&case.input, &[rejected.edit()]), Err(EditError::Unwritable(_))) {
                failures.push(format!(
                    "{}: [{}] {}={} is not rejected",
                    case.name, rejected.section, rejected.key, rejected.value
                ));
            }
        }
        let edits: Vec<Edit> = case.edits.iter().map(OwnedEdit::edit).collect();
        let result = ini::edit(&case.input, &edits);
        match (&case.refused, result) {
            (Some(expected), Err(EditError::Refused(refusal))) => {
                let actual = render_refusal(&refusal);
                if &actual != expected {
                    failures.push(format!("{}: refused as {actual:?}, expected {expected:?}", case.name));
                }
            }
            (None, Ok(output)) => {
                let expected = read(&dir.join("expected.ini"));
                if output != expected {
                    failures.push(format!(
                        "{}: output differs from expected.ini\n  expected: {}\n  actual:   {}",
                        case.name,
                        escape(&expected),
                        escape(&output)
                    ));
                    continue;
                }
                failures.extend(read_back(&case, &output).into_iter().map(|p| format!("{}: {p}", case.name)));
            }
            (expected, result) => {
                failures.push(format!("{}: expected refusal {expected:?}, got {result:?}", case.name))
            }
        }
    }
    assert!(ran > 0, "no editor case ran");
    assert_no_failures("editor cases", failures);
}

/// The codec names codecs/cases.tsv takes, as the fixture README lists them.
const CODEC_NAMES: [&str; 15] = [
    "bool",
    "int",
    "int[1,65535]",
    "hex32",
    "hex64",
    "float",
    "double",
    "float[0,1]",
    "string",
    "enum",
    "color",
    "list<hex32>",
    "list<hex64>",
    "list<string>",
    "player_list",
];

/// The rows of codecs/cases.tsv whose codec is `codec`, after checking that every row names a
/// codec the README lists and that `codec` has exactly `count` rows. The count is pinned so a
/// row turned into a note or moved to another codec by a one-byte change fails.
fn codec_rows(codec: &str, count: usize) -> Vec<String> {
    let mut rows = Vec::new();
    for line in tsv_lines(&fixtures("codecs").join("cases.tsv")) {
        let name = line.split('\t').next().unwrap();
        assert!(CODEC_NAMES.contains(&name), "{line}: '{name}' is not a codec the fixture README lists");
        if name == codec {
            rows.push(line);
        }
    }
    assert_eq!(rows.len(), count, "{codec} rows in codecs/cases.tsv");
    rows
}

#[test]
fn bool_codec_cases() {
    let mut failures = Vec::new();
    for line in codec_rows("bool", 42) {
        let f: Vec<&str> = line.split('\t').collect();
        let input = unescape(f[1]);
        let read = codec::read_bool(&input);
        let ok = match (f[2], &read) {
            ("invalid", Err(e)) => e.starts_with("expected") && f.len() == 3,
            ("canonical", Ok(value)) => {
                let canonical = unescape(f[3]);
                codec::write_bool(*value).as_bytes() == canonical
                    && codec::read_bool(&canonical) == Ok(*value)
                    && f.len() == 4
            }
            _ => false,
        };
        if !ok {
            failures.push(format!("{line}: read as {read:?}"));
        }
    }
    assert_no_failures("bool codec rows", failures);
}

/// AccelaPlayers' codec, which Headstart reads to show the Tracker page's switches and writes
/// into every game it has on.
#[test]
fn player_list_codec_cases() {
    let mut failures = Vec::new();
    for line in codec_rows("player_list", 30) {
        let f: Vec<&str> = line.split('\t').collect();
        let input = unescape(f[1]);
        let read = super::defaults::read_players(&input);
        let ok = match (f[2], &read) {
            ("invalid", Err(_)) => f.len() == 3,
            ("canonical", Ok(players)) => {
                let canonical = unescape(f.get(3).copied().unwrap_or(""));
                super::defaults::write_players(players).as_bytes() == canonical
                    && super::defaults::read_players(&canonical).as_ref().ok() == Some(players)
            }
            _ => false,
        };
        if !ok {
            failures.push(format!("{line}: read as {read:?}"));
        }
    }
    assert_no_failures("player_list codec rows", failures);
}

#[test]
fn tracking_modes_match_preference_modes() {
    let conformance = read_json(&core_data().join("pipeline-conformance.json"));
    let block = &conformance["preference_modes"]["tracking_mode"];
    assert_eq!(
        block["channels"],
        serde_json::json!(["RotationEnabled", "PositionEnabled"]),
        "the channels are encode's (rotation, position)"
    );
    let modes = block["modes"].as_array().expect("tracking_mode has a modes array");
    let mut listed = BTreeSet::new();
    for entry in modes {
        let name = entry["name"].as_str().expect("a mode has a name");
        let mode = TrackingMode::ALL
            .into_iter()
            .find(|m| m.name() == name)
            .unwrap_or_else(|| panic!("no TrackingMode is named {name}"));
        let pair = (
            entry["RotationEnabled"].as_bool().expect("a bool RotationEnabled"),
            entry["PositionEnabled"].as_bool().expect("a bool PositionEnabled"),
        );
        assert_eq!(mode.encode(), pair, "{name} encodes as preference_modes lists it");
        assert_eq!(TrackingMode::decode(pair.0, pair.1), Some(mode), "{name} decodes from its pair");
        listed.insert(pair);
    }
    assert_eq!(modes.len(), TrackingMode::ALL.len(), "preference_modes lists every mode once");
    assert_eq!(listed.len(), modes.len(), "no two modes share a pair");
    for rotation in [false, true] {
        for position in [false, true] {
            if !listed.contains(&(rotation, position)) {
                assert_eq!(
                    TrackingMode::decode(rotation, position),
                    None,
                    "({rotation}, {position}) is unrepresentable"
                );
            }
        }
    }
}

#[derive(Clone, Copy)]
enum NumberCodec {
    Int(IntCodec),
    Float(FloatCodec),
}

/// A `canonical` row reads, writes exactly the canonical text, reads that back as the same
/// value (a float bit for bit, matching the bits field) and writes it again unchanged. An
/// `invalid` row is refused with a text naming what was expected.
fn number_case_problem(codec: NumberCodec, input: &[u8], rest: &[&str]) -> Option<String> {
    let bits = |value: f32| format!("0x{:08X}", value.to_bits());
    match codec {
        NumberCodec::Int(codec) => match (codec.read(input), rest) {
            (Err(e), ["invalid"]) if e.starts_with("expected") => None,
            (Ok(value), ["canonical", canonical]) => {
                let written = codec.write(value);
                let again = codec.read(written.as_bytes());
                let stable = again.clone().map(|v| codec.write(v)) == Ok(written.clone());
                (written.as_bytes() != unescape(canonical) || again != Ok(value) || !stable)
                    .then(|| format!("read as {value}, written as '{written}', read back as {again:?}"))
            }
            (read, _) => Some(format!("read as {read:?}")),
        },
        NumberCodec::Float(codec) => match (codec.read(input), rest) {
            (Err(e), ["invalid"]) if e.starts_with("expected") => None,
            (Ok(value), ["canonical", canonical, expected_bits]) => {
                let written = codec.write(value);
                let again = codec.read(written.as_bytes()).map(bits);
                let stable = codec.read(written.as_bytes()).map(|v| codec.write(v) == written) == Ok(true);
                (written.as_bytes() != unescape(canonical)
                    || bits(value) != *expected_bits
                    || again != Ok(bits(value))
                    || !stable)
                    .then(|| format!("read as {}, written as '{written}', read back as {again:?}", bits(value)))
            }
            (read, _) => Some(format!("read as {:?}", read.map(bits))),
        },
    }
}

#[test]
fn number_codec_cases() {
    let codecs = [
        ("int", 33, NumberCodec::Int(IntCodec::ANY)),
        ("int[1,65535]", 10, NumberCodec::Int(IntCodec::new(1, 65535))),
        ("float", 91, NumberCodec::Float(FloatCodec::ANY)),
        ("float[0,1]", 13, NumberCodec::Float(FloatCodec::new(0.0, 1.0))),
    ];
    let mut failures = Vec::new();
    for (name, count, codec) in codecs {
        for line in codec_rows(name, count) {
            let f: Vec<&str> = line.split('\t').collect();
            if let Some(problem) = number_case_problem(codec, &unescape(f[1]), &f[2..]) {
                failures.push(format!("{line}: {problem}"));
            }
        }
    }
    assert_no_failures("number codec rows", failures);
}

/// The native rows of keys/cases.tsv: core's C++ reader, the one every Headstart backend reads
/// hotkeys with. The unity rows are core's C# reader, which no Headstart code ports.
#[test]
fn hotkey_cases() {
    let mut ran = BTreeMap::from([("native", 0usize), ("unity", 0usize)]);
    let mut failures = Vec::new();
    for line in tsv_lines(&fixtures("keys").join("cases.tsv")) {
        let f: Vec<&str> = line.split('\t').collect();
        *ran.get_mut(f[0]).unwrap_or_else(|| panic!("{line}: unknown dialect '{}'", f[0])) += 1;
        if f[0] != "native" {
            continue;
        }
        let read = codec::read_hotkeys(&unescape(f[1]));
        let ok = match (&read, &f[2..]) {
            (Err(e), ["invalid"]) => e.contains("expected"),
            (Ok(bindings), ["canonical", canonical]) => {
                let written = codec::write_hotkeys(bindings);
                let again: Result<Vec<Binding>, String> = codec::read_hotkeys(written.as_bytes());
                written.as_bytes() == unescape(canonical)
                    && again.as_ref() == Ok(bindings)
                    && again.map(|b| codec::write_hotkeys(&b)) == Ok(written)
            }
            _ => false,
        };
        if !ok {
            failures.push(format!("{line}: read as {:?}", read.map(|b| codec::write_hotkeys(&b))));
        }
    }
    assert_eq!(
        ran,
        BTreeMap::from([("native", 208), ("unity", 140)]),
        "rows per dialect in keys/cases.tsv, pinned so a row turned into a note fails"
    );
    assert_no_failures("hotkey rows", failures);
}

#[test]
fn key_table_matches_keys_json() {
    let json = read_json(&core_data().join("keys.json"));
    let modifiers: Vec<&str> = json["modifiers"]
        .as_array()
        .expect("keys.json has a modifiers array")
        .iter()
        .map(|m| m["name"].as_str().expect("a modifier has a name"))
        .collect();
    assert_eq!(modifiers, MODIFIERS, "the modifiers and their order");
    let modifier_keys: Vec<(u8, [&str; 2])> = json["modifiers"]
        .as_array()
        .unwrap()
        .iter()
        .map(|m| {
            let vk = m["vk"].as_str().expect("a modifier has a vk");
            let digits = vk.strip_prefix("0x").expect("a vk is written 0x..");
            let unity: Vec<&str> = m["unity"]
                .as_array()
                .expect("a modifier has its unity keys")
                .iter()
                .map(|k| k.as_str().unwrap())
                .collect();
            (
                u8::from_str_radix(digits, 16).expect("a vk is one byte"),
                <[&str; 2]>::try_from(unity).expect("a modifier has a left and a right key"),
            )
        })
        .collect();
    assert_eq!(modifier_keys, MODIFIER_KEYS, "each modifier's own code and its left and right keys");

    let keys = json["keys"].as_array().expect("keys.json has a keys array");
    assert_eq!(keys.len(), KEYS.len(), "the number of keys");
    for (n, (entry, key)) in keys.iter().zip(KEYS.iter()).enumerate() {
        let fields: BTreeSet<&str> =
            entry.as_object().expect("a key is an object").keys().map(String::as_str).collect();
        assert!(
            fields.is_subset(&BTreeSet::from(["name", "aliases", "vk", "unity"])),
            "key {n} has a field the table does not restate: {fields:?}"
        );
        let aliases: Vec<&str> =
            entry["aliases"].as_array().map(|a| a.iter().map(|x| x.as_str().unwrap()).collect()).unwrap_or_default();
        let vk = entry["vk"].as_str().map(|text| {
            let digits = text.strip_prefix("0x").expect("a vk is written 0x..");
            u8::from_str_radix(digits, 16).expect("a vk is one byte")
        });
        assert_eq!(
            (entry["name"].as_str(), aliases, vk, entry["unity"].as_u64()),
            (Some(key.name), key.aliases.to_vec(), key.vk, Some(u64::from(key.unity))),
            "key {n}"
        );
    }

    let mut names = BTreeSet::new();
    for spelling in KEYS
        .iter()
        .flat_map(|k| std::iter::once(k.name).chain(k.aliases.iter().copied()))
        .chain(MODIFIERS)
        .chain([json["unity_unbound"]["name"].as_str().unwrap()])
    {
        assert!(names.insert(spelling.to_ascii_lowercase()), "{spelling} names two things");
    }
    let vks: BTreeSet<u8> = KEYS.iter().filter_map(|k| k.vk).collect();
    assert_eq!(vks.len(), KEYS.iter().filter(|k| k.vk.is_some()).count(), "no two keys share a virtual-key code");
    let unity: BTreeSet<u16> = KEYS.iter().map(|k| k.unity).collect();
    assert_eq!(unity.len(), KEYS.len(), "no two keys share a Unity value");
}

/// The rows of a global/read-* expected.tsv as the reader renders them. A `line`, `pair` or
/// `format` row is a mod's log text, which Headstart does not write: it is kept as its kind, its
/// concept for `line`, and the built-in the text names for `line` and `pair`, which is the value
/// Headstart reports the games use instead.
fn global_rows(input: &[u8]) -> Vec<String> {
    let read = defaults::read_defaults(input);
    if let Some(reason) = read.status.unreadable_reason() {
        return vec![format!("unreadable\t{}", escape(reason.as_bytes()))];
    }
    let mut rows = Vec::new();
    if let DefaultsStatus::NewerFormat(_) = read.status {
        rows.push("format".to_string());
    }
    let mut lines = Vec::new();
    let mut pair = BTreeMap::new();
    for (row, found) in GLOBAL_ROWS.iter().zip(&read.rows) {
        match found {
            RowRead::Missing => {}
            RowRead::Accepted { line, text, .. } => {
                rows.push(format!("value\t{}\taccepted\t{line}\t{}", row.id, escape(text)));
            }
            RowRead::Refused { line, section, key, text, reason, built_in } => {
                rows.push(format!(
                    "value\t{}\trefused\t{line}\t{}\t{}\t{}\t{}",
                    row.id,
                    escape(section),
                    escape(key),
                    escape(text),
                    escape(reason.as_bytes())
                ));
                if ["RotationEnabled", "PositionEnabled"].contains(&row.id) {
                    pair.insert(row.id, *built_in);
                } else {
                    lines.push(format!("line\t{}\t{built_in}", row.id));
                }
            }
        }
    }
    rows.extend(lines);
    if !pair.is_empty() {
        let built_in = |id: &str| match pair.get(id) {
            Some(refused) => *refused,
            None => GLOBAL_ROWS.iter().find(|row| row.id == id).expect("a global row").built_in,
        };
        rows.push(format!("pair\t{}\t{}", built_in("RotationEnabled"), built_in("PositionEnabled")));
    }
    rows
}

/// The built-in a mod's log text says is used: what stands between the last "so the built-in "
/// and `suffix`, at the end of the text.
fn named_built_in<'a>(text: &'a str, suffix: &str) -> &'a str {
    let lead = "so the built-in ";
    let start = text.rfind(lead).unwrap_or_else(|| panic!("no '{lead}' in: {text}")) + lead.len();
    text[start..].strip_suffix(suffix).unwrap_or_else(|| panic!("'{suffix}' does not end: {text}"))
}

fn without_log_text(row: &str) -> String {
    let fields: Vec<&str> = row.split('\t').collect();
    match fields[0] {
        "unreadable" | "value" => row.to_string(),
        "line" => {
            assert_eq!(fields.len(), 3, "a line row is concept and text: {row}");
            let built_in = named_built_in(fields[2], " is used.");
            format!("line\t{}\t{built_in}", fields[1])
        }
        "pair" => {
            assert_eq!(fields.len(), 2, "a pair row is one text: {row}");
            let named = named_built_in(fields[1], " are used.");
            let (rotation, position) =
                named.split_once(" and ").unwrap_or_else(|| panic!("the pair's built-in is two rows: {row}"));
            let value = |prefix: &'static str, part: &str| {
                part.strip_prefix(prefix)
                    .unwrap_or_else(|| panic!("'{part}' does not start {prefix}: {row}"))
                    .to_string()
            };
            format!("pair\t{}\t{}", value("RotationEnabled=", rotation), value("PositionEnabled=", position))
        }
        "format" => {
            assert_eq!(fields.len(), 2, "a format row is one text: {row}");
            fields[0].to_string()
        }
        other => panic!("'{other}' is not a row global/ read cases have: {row}"),
    }
}

#[test]
fn global_read_cases() {
    let dir = fixtures("global");
    let cases = case_dirs(&dir);
    let names: Vec<String> = cases.iter().map(|c| name(c)).collect();
    assert!(names.iter().all(|n| n.starts_with("read-")), "global/ holds only read-* case directories: {names:?}");
    assert_eq!(cases.len(), 26, "read-* cases under global/, pinned so a case that goes missing fails");
    let mut failures = Vec::new();
    for case in cases {
        let input = read(&case.join("input.ini"));
        let expected: Vec<String> =
            tsv_lines(&case.join("expected.tsv")).iter().map(|row| without_log_text(row)).collect();
        let actual = global_rows(&input);
        if actual != expected {
            failures.push(format!(
                "{}:\n  expected:\n    {}\n  actual:\n    {}",
                name(&case),
                expected.join("\n    "),
                actual.join("\n    ")
            ));
        }
    }
    assert_no_failures("global read cases", failures);
}

#[test]
fn global_rows_match_config_schema() {
    let schema = read_json(&core_data().join("config-schema.json"));
    let concepts = schema["concepts"].as_array().expect("config-schema.json has a concepts array");
    let mut global = Vec::new();
    for concept in concepts {
        let id = concept["id"].as_str().expect("a concept has an id");
        let canonical = concept["canonical"].as_bool() == Some(true);
        match (canonical, &concept["global"]) {
            (true, Value::Bool(true)) => global.push(concept),
            (true, Value::Bool(false)) | (false, Value::Null) => {}
            (_, other) => panic!("{id}: canonical {canonical} with global {other}"),
        }
    }
    let ids: Vec<&str> = global.iter().map(|c| c["id"].as_str().unwrap()).collect();
    let rows: Vec<&str> = GLOBAL_ROWS.iter().map(|r| r.id).collect();
    assert_eq!(rows, ids, "the global concepts, in the schema's order");
    for not_global in ["CollisionMargin", "CollisionChannel"] {
        assert!(defaults::global_row(not_global).is_none(), "{not_global}");
    }

    for (concept, row) in global.iter().zip(GLOBAL_ROWS.iter()) {
        let id = row.id;
        assert_eq!(
            (concept["section"].as_str(), concept["key"].as_str()),
            (Some(row.section), Some(row.key)),
            "{id}: section and key"
        );
        let range = &concept["range"];
        let bound = |name: &str| range.get(name).and_then(Value::as_f64);
        let codec = match (concept["type"].as_str(), concept.get("codec")) {
            (Some("bool"), None) => RowCodec::Bool,
            (Some("int"), None) => RowCodec::Int {
                min: bound("min").map_or(i32::MIN, |m| m as i32),
                max: bound("max").map_or(i32::MAX, |m| m as i32),
            },
            (Some("float"), None) => RowCodec::Float {
                min: bound("min").map_or(f32::MIN, |m| m as f32),
                max: bound("max").map_or(f32::MAX, |m| m as f32),
            },
            (Some("string"), Some(Value::String(codec))) if codec == "hotkey" => RowCodec::Hotkeys,
            (Some("string"), Some(Value::String(codec))) if codec == "player_list" => RowCodec::Players,
            (kind, codec) => panic!("{id}: type {kind:?} with codec {codec:?} is not restated"),
        };
        assert_eq!(row.codec, codec, "{id}: type, codec and range");
        if matches!(codec, RowCodec::Bool | RowCodec::Hotkeys | RowCodec::Players) {
            assert!(range.is_null(), "{id}: a range Headstart does not restate");
        }
        if let Some(fields) = range.as_object() {
            for (name, value) in fields {
                assert!(
                    ["min", "max"].contains(&name.as_str()) && value.is_number(),
                    "{id}: range field {name} is not restated"
                );
            }
        }

        let built_in = concept.get("canonical_default").unwrap_or(&concept["default"]);
        let written = match codec {
            RowCodec::Bool => codec::write_bool(built_in.as_bool().expect("a bool default")).to_string(),
            RowCodec::Int { min, max } => {
                let n = built_in.as_i64().expect("an int default");
                IntCodec::new(min, max)
                    .try_write(i32::try_from(n).expect("an i32 default"))
                    .unwrap_or_else(|e| panic!("{id}: {e}"))
            }
            RowCodec::Float { min, max } => {
                let x = built_in.as_f64().expect("a float default") as f32;
                FloatCodec::new(min, max).try_write(x).unwrap_or_else(|e| panic!("{id}: {e}"))
            }
            RowCodec::Hotkeys => built_in.as_str().expect("a hotkey default").to_string(),
            RowCodec::Players => built_in.as_str().expect("a players default").to_string(),
        };
        assert_eq!(row.built_in, written, "{id}: the built-in value");
        let read = defaults::accept(row, row.built_in.as_bytes())
            .unwrap_or_else(|e| panic!("{id}: its built-in is refused: {e}"));
        if !["RotationEnabled", "PositionEnabled"].contains(&id) {
            let written = defaults::new_defaults(&[DefaultsChange::Set { id, value: read }])
                .unwrap_or_else(|e| panic!("{id}: {e}"));
            let line = format!("\r\n{}={}\r\n", row.key, row.built_in);
            assert!(
                written.windows(line.len()).any(|w| w == line.as_bytes()),
                "{id}: its built-in is written as the built-in text"
            );
        }
    }
}

/// The names in keys.json that have a `vk` and are not a Ctrl, Shift or Alt key, the names
/// `modifiers` gives as `unity`, in keys.json's order.
fn defaults_ini_key_names(json: &Value) -> Vec<String> {
    let modifier_keys: BTreeSet<&str> = json["modifiers"]
        .as_array()
        .expect("keys.json has a modifiers array")
        .iter()
        .flat_map(|m| m["unity"].as_array().expect("a modifier has its unity keys"))
        .map(|k| k.as_str().expect("a unity key is a name"))
        .collect();
    assert_eq!(modifier_keys.len(), 6, "the Ctrl, Shift and Alt keys");
    json["keys"]
        .as_array()
        .expect("keys.json has a keys array")
        .iter()
        .filter(|k| k.get("vk").is_some())
        .map(|k| k["name"].as_str().expect("a key has a name"))
        .filter(|name| !modifier_keys.contains(name))
        .map(str::to_string)
        .collect()
}

#[test]
fn defaults_key_names_are_the_keys_json_names_with_a_vk() {
    let json = read_json(&core_data().join("keys.json"));
    let with_vk: BTreeSet<String> = defaults_ini_key_names(&json).into_iter().collect();
    assert_eq!(with_vk.len(), 98, "names with a vk in keys.json, less the Ctrl, Shift and Alt keys");

    let toggle = defaults::global_row("ToggleKey").unwrap();
    let spellings = KEYS
        .iter()
        .flat_map(|k| std::iter::once(k.name).chain(k.aliases.iter().copied()))
        .chain(MODIFIERS)
        .chain([json["unity_unbound"]["name"].as_str().unwrap()]);
    let mut taken = BTreeSet::new();
    for spelling in spellings {
        let lower = spelling.to_ascii_lowercase();
        let upper = spelling.to_ascii_uppercase();
        let reads = [spelling, lower.as_str(), upper.as_str()]
            .map(|s| defaults::accept(toggle, format!("Ctrl+{s}").as_bytes()).is_ok());
        assert!(reads.iter().all(|&r| r == reads[0]), "{spelling} reads in one letter case and not another");
        if reads[0] {
            taken.insert(spelling.to_string());
        }
    }
    assert_eq!(taken, with_vk, "the key names Defaults.ini takes");
    for code in ["0x23", "0x5B", "0xBA", "0x10"] {
        assert_eq!(
            defaults::accept(toggle, code.as_bytes()),
            Err(format!("{code} is not one of the key names this file takes"))
        );
    }
}

/// Each line with its ending, up to the first line that opens a section.
fn lines_before_first_section(bytes: &[u8]) -> Vec<u8> {
    lines_with_endings(bytes)
        .into_iter()
        .take_while(|line| trim(line).first() != Some(&b'['))
        .flatten()
        .copied()
        .collect()
}

#[test]
fn header_lines_are_the_fixture_header() {
    let fixture = read(&fixtures("global").join("Defaults.ini"));
    let header = lines_before_first_section(&fixture);
    assert!(!header.is_empty(), "the fixture has a header");
    assert_eq!(
        escape(&lines_before_first_section(&defaults::short_file())),
        escape(&header),
        "the lines before [CameraUnlock]"
    );
    assert_eq!(defaults::short_file()[header.len()..], b"[CameraUnlock]\r\nConfigFormat=1\r\n"[..]);
}

#[test]
fn a_new_game_file_starts_with_the_lines_core_renders_before_the_settings() {
    let fresh = read(&fixtures("head-tracking").join("all-concepts-fresh.ini"));
    let stamp = b"ConfigFormat=1\r\n";
    let end = fresh.windows(stamp.len()).position(|w| w == stamp).expect("the fresh file is stamped") + stamp.len();
    let name = |display: &str| format!("; {display} head tracking settings.");
    let expected = String::from_utf8(fresh[..end].to_vec()).unwrap().replacen(
        &name("Fixture Game"),
        &name("Universal Head Tracking"),
        1,
    );
    assert_eq!(escape(&game::short_file()), escape(expected.as_bytes()));
}

#[test]
fn the_fixture_defaults_ini_reads_as_every_built_in() {
    let fixture = read(&fixtures("global").join("Defaults.ini"));
    let read = defaults::read_defaults(&fixture);
    assert_eq!(read.status, DefaultsStatus::Readable);
    let mut changes = Vec::new();
    for (row, found) in GLOBAL_ROWS.iter().zip(&read.rows) {
        match found {
            RowRead::Accepted { text, value, .. } if text == row.built_in.as_bytes() => {
                if !["RotationEnabled", "PositionEnabled"].contains(&row.id) {
                    changes.push(DefaultsChange::Set { id: row.id, value: value.clone() });
                }
            }
            other => panic!("{}: {other:?}, not the built-in {}", row.id, row.built_in),
        }
    }
    changes.push(DefaultsChange::TrackingMode(TrackingMode::Both));
    assert_eq!(
        defaults::edit_defaults(&fixture, &changes).map(|b| escape(&b)),
        Ok(escape(&fixture)),
        "every built-in written over itself leaves the file as it was"
    );
}

#[test]
fn each_rows_help_is_the_comment_above_its_key_in_the_fixture() {
    let fixture = read(&fixtures("global").join("Defaults.ini"));
    let lines: Vec<&[u8]> = lines_with_endings(&fixture).into_iter().map(|line| trim(without_ending(line))).collect();
    let mut failures = Vec::new();
    for row in &GLOBAL_ROWS {
        let mut section = Vec::new();
        let mut found = None;
        for (i, line) in lines.iter().enumerate() {
            if line.first() == Some(&b'[') {
                section = line.to_vec();
            } else if section == format!("[{}]", row.section).as_bytes()
                && line.starts_with(format!("{}=", row.key).as_bytes())
            {
                found = Some(i);
            }
        }
        let at = found.unwrap_or_else(|| panic!("{} is not in the fixture", row.id));
        let comments: Vec<String> = lines[..at]
            .iter()
            .rev()
            .take_while(|line| line.first() == Some(&b';'))
            .map(|line| String::from_utf8_lossy(trim(&line[1..])).into_owned())
            .collect::<Vec<_>>()
            .into_iter()
            .rev()
            .collect();
        let expected = comments.join(" ");
        if defaults::help(row.id) != expected {
            failures.push(format!("{}: {:?}, the fixture says {expected:?}", row.id, defaults::help(row.id)));
        }
    }
    assert!(failures.is_empty(), "{failures:#?}");
}

#[test]
fn key_names_are_the_names_defaults_ini_takes_in_keys_json_order() {
    let json = read_json(&core_data().join("keys.json"));
    assert_eq!(defaults::key_names(), defaults_ini_key_names(&json));
    let toggle = defaults::global_row("ToggleKey").unwrap();
    for name in defaults::key_names() {
        for binding in [name.to_string(), format!("Ctrl+Shift+Alt+{name}")] {
            assert!(defaults::accept(toggle, binding.as_bytes()).is_ok(), "{binding} is refused");
        }
    }
}
