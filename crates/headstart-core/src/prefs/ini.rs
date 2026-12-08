// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The canonical INI dialect of cameraunlock-core (docs/canonical-config.md, "Line grammar"
//! and "The stamp and ConfigFormat"): a reader and an editor on bytes, ported from core's
//! `ParseCanonicalIni`, `HasCanonicalStamp` and `EditIni` and held to the same fixtures.
//! Nothing here decodes text or touches the file system.

pub const STAMP_SECTION: &str = "CameraUnlock";
const FORMAT_KEY: &str = "ConfigFormat";
/// The only dialect version. A file stating a higher one is read, but never edited.
pub const CONFIG_FORMAT: i32 = 1;

const UTF8_MARK: &[u8] = b"\xEF\xBB\xBF";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReadStatus {
    Readable,
    /// The bytes start with a UTF-16 byte order mark, FF FE or FE FF.
    Utf16,
    /// The bytes hold a 0x00 byte; `line` is the 1-based line of the first one.
    NulByte {
        line: usize,
    },
}

/// The reader's own kinds, numbered as core's `CanonicalDiagnosticKind`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum DiagnosticKind {
    TextAfterSectionHeader = 1,
    UnclosedSectionHeader = 2,
    EmptySectionName = 3,
    EmptyKey = 4,
    MissingEquals = 5,
    KeyOutsideSection = 6,
    DuplicateKey = 7,
    ConfigFormatMissing = 8,
    ConfigFormatInvalid = 9,
    ConfigFormatNewer = 10,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Diagnostic {
    pub kind: DiagnosticKind,
    /// 1-based, ascending, never empty.
    pub lines: Vec<usize>,
    pub section: Vec<u8>,
    pub key: Vec<u8>,
    pub value: Vec<u8>,
}

/// One key of a section: its last occurrence.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct KeyValue {
    /// Spelled as on `line`.
    pub key: Vec<u8>,
    /// The bytes after the '=', trimmed of spaces and tabs.
    pub value: Vec<u8>,
    pub line: usize,
    pub earlier_lines: Vec<usize>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Section {
    /// Spelled as its first header spells it.
    pub name: Vec<u8>,
    /// Line of its first header.
    pub line: usize,
    /// In the order each key first occurs.
    pub values: Vec<KeyValue>,
}

impl Section {
    pub fn find(&self, key: &str) -> Option<&KeyValue> {
        self.values.iter().find(|v| eq_ignore_ascii_case(&v.key, key.as_bytes()))
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CanonicalIni {
    pub status: ReadStatus,
    /// Whether a line opens a `[CameraUnlock]` section. Also answered for an unreadable
    /// file: a UTF-16 one is searched in its UTF-16 text, and a NUL does not hide it.
    pub stamped: bool,
    /// `[CameraUnlock] ConfigFormat` as read (saturated at `i32::MAX`), `CONFIG_FORMAT` when
    /// it is missing or not a format number, and 0 when the file is unreadable.
    pub format: i32,
    /// Empty when the file is unreadable.
    pub sections: Vec<Section>,
    /// By first line, then kind. Empty when the file is unreadable.
    pub diagnostics: Vec<Diagnostic>,
}

impl CanonicalIni {
    pub fn find_section(&self, name: &str) -> Option<&Section> {
        self.sections.iter().find(|s| eq_ignore_ascii_case(&s.name, name.as_bytes()))
    }

    pub fn find(&self, section: &str, key: &str) -> Option<&KeyValue> {
        self.find_section(section)?.find(key)
    }
}

fn eq_ignore_ascii_case(a: &[u8], b: &[u8]) -> bool {
    a.eq_ignore_ascii_case(b)
}

fn is_space_or_tab(b: u8) -> bool {
    b == b' ' || b == b'\t'
}

fn is_line_end(b: u8) -> bool {
    b == b'\r' || b == b'\n'
}

/// Trims spaces and tabs, the dialect's only whitespace.
pub(super) fn trim(bytes: &[u8]) -> &[u8] {
    let begin = bytes.iter().position(|&b| !is_space_or_tab(b)).unwrap_or(bytes.len());
    let end = bytes.iter().rposition(|&b| !is_space_or_tab(b)).map_or(begin, |i| i + 1);
    &bytes[begin..end]
}

fn starts_with_utf16_mark(bytes: &[u8]) -> bool {
    bytes.starts_with(b"\xFF\xFE") || bytes.starts_with(b"\xFE\xFF")
}

/// Each line after a UTF-8 mark at offset 0, untrimmed and without its ending, with its
/// 1-based number. CRLF, LF and a lone CR each end a line.
fn each_line(bytes: &[u8]) -> impl Iterator<Item = (usize, &[u8])> {
    let mut pos = if bytes.starts_with(UTF8_MARK) { UTF8_MARK.len() } else { 0 };
    let mut number = 0;
    std::iter::from_fn(move || {
        if pos >= bytes.len() {
            return None;
        }
        let end = bytes[pos..].iter().position(|&b| is_line_end(b)).map_or(bytes.len(), |i| pos + i);
        let line = &bytes[pos..end];
        pos = if end + 1 < bytes.len() && bytes[end] == b'\r' && bytes[end + 1] == b'\n' { end + 2 } else { end + 1 };
        number += 1;
        Some((number, line))
    })
}

fn line_of_offset(bytes: &[u8], offset: usize) -> usize {
    1 + (0..offset)
        .filter(|&i| bytes[i] == b'\n' || (bytes[i] == b'\r' && (i + 1 >= bytes.len() || bytes[i + 1] != b'\n')))
        .count()
}

struct Header<'a> {
    closed: bool,
    name: &'a [u8],
    trailing: &'a [u8],
}

/// `line` is trimmed and starts with '['.
fn parse_header(line: &[u8]) -> Header<'_> {
    match line[1..].iter().position(|&b| b == b']') {
        None => Header { closed: false, name: &[], trailing: &[] },
        Some(i) => Header { closed: true, name: trim(&line[1..1 + i]), trailing: trim(&line[2 + i..]) },
    }
}

fn has_stamp_in(bytes: &[u8]) -> bool {
    each_line(bytes).any(|(_, raw)| {
        let line = trim(raw);
        if line.first() != Some(&b'[') {
            return false;
        }
        let header = parse_header(line);
        header.closed && eq_ignore_ascii_case(header.name, STAMP_SECTION.as_bytes())
    })
}

/// Every UTF-16 code unit above 0x7F becomes 0x80, which neither the header rule nor the
/// name `CameraUnlock` treats specially. An odd last byte is not a unit and is dropped.
fn narrow_utf16(bytes: &[u8]) -> Vec<u8> {
    let little_endian = bytes[0] == 0xFF;
    bytes[2..]
        .chunks_exact(2)
        .map(|pair| {
            let unit = if little_endian {
                u16::from_le_bytes([pair[0], pair[1]])
            } else {
                u16::from_be_bytes([pair[0], pair[1]])
            };
            if unit < 0x80 {
                unit as u8
            } else {
                0x80
            }
        })
        .collect()
}

fn has_stamp(bytes: &[u8]) -> bool {
    if starts_with_utf16_mark(bytes) {
        has_stamp_in(&narrow_utf16(bytes))
    } else {
        has_stamp_in(bytes)
    }
}

fn diagnostic(kind: DiagnosticKind, line: usize, section: &[u8], key: &[u8], value: &[u8]) -> Diagnostic {
    Diagnostic { kind, lines: vec![line], section: section.to_vec(), key: key.to_vec(), value: value.to_vec() }
}

/// ConfigFormat's number, or None when the value is not digits only, or is 0.
fn parse_format_number(value: &[u8]) -> Option<i32> {
    if value.is_empty() || !value.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let number = value.iter().fold(0i64, |n, &d| {
        if n < i32::MAX as i64 {
            (n * 10 + (d - b'0') as i64).min(i32::MAX as i64)
        } else {
            n
        }
    });
    (number >= 1).then_some(number as i32)
}

pub fn parse(bytes: &[u8]) -> CanonicalIni {
    let stamped = has_stamp(bytes);
    let unreadable =
        |status| CanonicalIni { status, stamped, format: 0, sections: Vec::new(), diagnostics: Vec::new() };
    if starts_with_utf16_mark(bytes) {
        return unreadable(ReadStatus::Utf16);
    }
    if let Some(nul) = bytes.iter().position(|&b| b == 0) {
        return unreadable(ReadStatus::NulByte { line: line_of_offset(bytes, nul) });
    }

    let mut sections: Vec<Section> = Vec::new();
    let mut diagnostics = Vec::new();
    let mut current: Option<usize> = None;
    let mut stamp_header_line = None;
    for (number, raw) in each_line(bytes) {
        let line = trim(raw);
        if line.is_empty() || line[0] == b';' || line[0] == b'#' {
            continue;
        }
        if line[0] == b'[' {
            let header = parse_header(line);
            current = None;
            if !header.closed {
                diagnostics.push(diagnostic(DiagnosticKind::UnclosedSectionHeader, number, b"", b"", line));
                continue;
            }
            if !header.trailing.is_empty() {
                diagnostics.push(diagnostic(
                    DiagnosticKind::TextAfterSectionHeader,
                    number,
                    header.name,
                    b"",
                    header.trailing,
                ));
            }
            if header.name.is_empty() {
                diagnostics.push(diagnostic(DiagnosticKind::EmptySectionName, number, b"", b"", line));
                continue;
            }
            current = sections.iter().position(|s| eq_ignore_ascii_case(&s.name, header.name));
            if current.is_none() {
                current = Some(sections.len());
                sections.push(Section { name: header.name.to_vec(), line: number, values: Vec::new() });
                if stamp_header_line.is_none() && eq_ignore_ascii_case(header.name, STAMP_SECTION.as_bytes()) {
                    stamp_header_line = Some(number);
                }
            }
            continue;
        }

        let Some(equals) = line.iter().position(|&b| b == b'=') else {
            diagnostics.push(diagnostic(DiagnosticKind::MissingEquals, number, b"", b"", line));
            continue;
        };
        let key = trim(&line[..equals]);
        let value = trim(&line[equals + 1..]);
        if key.is_empty() {
            diagnostics.push(diagnostic(DiagnosticKind::EmptyKey, number, b"", b"", line));
            continue;
        }
        let Some(index) = current else {
            diagnostics.push(diagnostic(DiagnosticKind::KeyOutsideSection, number, b"", key, value));
            continue;
        };
        let section = &mut sections[index];
        match section.values.iter_mut().find(|v| eq_ignore_ascii_case(&v.key, key)) {
            Some(existing) => {
                existing.earlier_lines.push(existing.line);
                existing.key = key.to_vec();
                existing.value = value.to_vec();
                existing.line = number;
            }
            None => section.values.push(KeyValue {
                key: key.to_vec(),
                value: value.to_vec(),
                line: number,
                earlier_lines: Vec::new(),
            }),
        }
    }

    for section in &sections {
        for value in section.values.iter().filter(|v| !v.earlier_lines.is_empty()) {
            let mut lines = value.earlier_lines.clone();
            lines.push(value.line);
            diagnostics.push(Diagnostic {
                kind: DiagnosticKind::DuplicateKey,
                lines,
                section: section.name.clone(),
                key: value.key.clone(),
                value: value.value.clone(),
            });
        }
    }

    let mut doc = CanonicalIni { status: ReadStatus::Readable, stamped, format: CONFIG_FORMAT, sections, diagnostics };
    read_format(&mut doc, stamp_header_line);
    doc.diagnostics.sort_by_key(|d| (d.lines[0], d.kind));
    doc
}

fn read_format(doc: &mut CanonicalIni, stamp_header_line: Option<usize>) {
    let Some(stamp) = doc.find_section(STAMP_SECTION) else {
        return;
    };
    let (format, found) = match stamp.find(FORMAT_KEY) {
        None => {
            let line = stamp_header_line.expect("a [CameraUnlock] section has a first header");
            (CONFIG_FORMAT, Some(diagnostic(DiagnosticKind::ConfigFormatMissing, line, &stamp.name, b"", b"")))
        }
        Some(f) => {
            let make = |kind| diagnostic(kind, f.line, &stamp.name, &f.key, &f.value);
            match parse_format_number(&f.value) {
                None => (CONFIG_FORMAT, Some(make(DiagnosticKind::ConfigFormatInvalid))),
                Some(number) => (number, (number > CONFIG_FORMAT).then(|| make(DiagnosticKind::ConfigFormatNewer))),
            }
        }
    };
    doc.format = format;
    doc.diagnostics.extend(found);
}

/// One change to a canonical document: give `key` in `[section]` the value `value`. Section
/// and key match ASCII case-insensitively and a replaced line keeps the file's spelling; an
/// inserted line and a new section are spelled as given here.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Edit<'a> {
    pub section: &'a str,
    pub key: &'a str,
    pub value: &'a str,
    pub insert_if_absent: bool,
}

/// Why `edit` produced no document, named as core's `IniEditRefusal`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Refusal {
    Utf16,
    /// `line` is the 1-based line of the first NUL, counted as the reader counts.
    NulByte {
        line: usize,
    },
    /// The edit's section and key as the caller spelled them.
    KeyNotFound {
        section: String,
        key: String,
    },
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EditError {
    /// An edit that could not be written so that it reads back as given. Core's editor
    /// throws for these.
    Unwritable(String),
    Refused(Refusal),
}

impl std::fmt::Display for EditError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            EditError::Unwritable(why) => f.write_str(why),
            EditError::Refused(refusal) => write!(f, "edit refused: {refusal:?}"),
        }
    }
}

fn require_printable_ascii(text: &str, what: &str) -> Result<(), EditError> {
    match text.bytes().find(|b| !(0x20..=0x7E).contains(b)) {
        None => Ok(()),
        Some(b) => Err(EditError::Unwritable(format!(
            "edit {what} holds the byte 0x{b:02X}, and only printable ASCII (0x20 to 0x7E) can be written"
        ))),
    }
}

/// A value may hold UTF-8, which the reader keeps as its bytes (a device's name in the
/// player's own language), and no control byte, which would end or corrupt the line. A `str`
/// is well-formed UTF-8 already.
fn require_value_text(text: &str) -> Result<(), EditError> {
    match text.bytes().find(|&b| b < 0x20 || b == 0x7F) {
        None => Ok(()),
        Some(b) => Err(EditError::Unwritable(format!(
            "edit value holds the byte 0x{b:02X}, a control byte, which cannot be written"
        ))),
    }
}

fn require_no_surrounding_space(text: &str, what: &str) -> Result<(), EditError> {
    if text.starts_with(' ') || text.ends_with(' ') {
        return Err(EditError::Unwritable(format!(
            "edit {what} '{text}' starts or ends with a space, which the reader trims away"
        )));
    }
    Ok(())
}

fn require_name(text: &str, what: &str) -> Result<(), EditError> {
    require_printable_ascii(text, what)?;
    if text.is_empty() {
        return Err(EditError::Unwritable(format!("edit {what} is empty")));
    }
    require_no_surrounding_space(text, what)
}

fn validate(edits: &[Edit]) -> Result<(), EditError> {
    for (i, edit) in edits.iter().enumerate() {
        require_name(edit.section, "section")?;
        require_name(edit.key, "key")?;
        require_value_text(edit.value)?;
        require_no_surrounding_space(edit.value, "value")?;
        if edit.section.contains(']') {
            return Err(EditError::Unwritable(format!(
                "edit section '{}' holds ']', which ends a section header",
                edit.section
            )));
        }
        if edit.key.starts_with(['[', ';', '#']) || edit.key.contains('=') {
            return Err(EditError::Unwritable(format!(
                "edit key '{}' would not read back as a key: it holds '=' or starts '[', ';' or '#'",
                edit.key
            )));
        }
        if edits[..i]
            .iter()
            .any(|e| e.section.eq_ignore_ascii_case(edit.section) && e.key.eq_ignore_ascii_case(edit.key))
        {
            return Err(EditError::Unwritable(format!("the batch edits [{}] {} twice", edit.section, edit.key)));
        }
    }
    Ok(())
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum LineKind {
    Other,
    Blank,
    Comment,
    Section,
    Key,
}

/// Byte offsets into the document. `name_*` is a section's name or a key line's key; a
/// header with no ']' is a section boundary that names no section.
#[derive(Clone, Copy)]
struct Line {
    begin: usize,
    content_end: usize,
    end: usize,
    kind: LineKind,
    name_begin: usize,
    name_end: usize,
    named: bool,
    value_begin: usize,
}

fn classify(s: &[u8], line: &mut Line) {
    let mut first = line.begin;
    while first < line.content_end && is_space_or_tab(s[first]) {
        first += 1;
    }
    let mut last = line.content_end;
    while last > first && is_space_or_tab(s[last - 1]) {
        last -= 1;
    }
    if first == last {
        line.kind = LineKind::Blank;
        return;
    }
    match s[first] {
        b';' | b'#' => line.kind = LineKind::Comment,
        b'[' => {
            line.kind = LineKind::Section;
            let Some(close) = s[first + 1..last].iter().position(|&b| b == b']').map(|i| first + 1 + i) else {
                return;
            };
            let mut name_begin = first + 1;
            let mut name_end = close;
            while name_begin < name_end && is_space_or_tab(s[name_begin]) {
                name_begin += 1;
            }
            while name_end > name_begin && is_space_or_tab(s[name_end - 1]) {
                name_end -= 1;
            }
            line.named = true;
            line.name_begin = name_begin;
            line.name_end = name_end;
        }
        _ => {
            let Some(eq) = s[first..last].iter().position(|&b| b == b'=').map(|i| first + i) else {
                return;
            };
            let mut key_end = eq;
            while key_end > first && is_space_or_tab(s[key_end - 1]) {
                key_end -= 1;
            }
            if key_end == first {
                return;
            }
            let mut value_begin = eq + 1;
            while value_begin < line.content_end && is_space_or_tab(s[value_begin]) {
                value_begin += 1;
            }
            line.kind = LineKind::Key;
            line.name_begin = first;
            line.name_end = key_end;
            line.value_begin = value_begin;
        }
    }
}

fn split_lines(s: &[u8], body: usize) -> (Vec<Line>, &'static [u8]) {
    let mut lines = Vec::new();
    let (mut crlf, mut lf, mut cr) = (0usize, 0usize, 0usize);
    let mut begin = body;
    while begin < s.len() {
        let content_end = s[begin..].iter().position(|&b| is_line_end(b)).map_or(s.len(), |i| begin + i);
        let end = if content_end == s.len() {
            content_end
        } else if s[content_end] == b'\r' && content_end + 1 < s.len() && s[content_end + 1] == b'\n' {
            crlf += 1;
            content_end + 2
        } else {
            if s[content_end] == b'\n' {
                lf += 1;
            } else {
                cr += 1;
            }
            content_end + 1
        };
        let mut line = Line {
            begin,
            content_end,
            end,
            kind: LineKind::Other,
            name_begin: 0,
            name_end: 0,
            named: false,
            value_begin: 0,
        };
        classify(s, &mut line);
        lines.push(line);
        begin = end;
    }
    let eol: &'static [u8] = if crlf >= lf && crlf >= cr {
        b"\r\n"
    } else if lf >= cr {
        b"\n"
    } else {
        b"\r"
    };
    (lines, eol)
}

fn last_line_is_blank(s: &[u8], body: usize) -> bool {
    let mut end = s.len();
    if end >= body + 2 && s[end - 2] == b'\r' && s[end - 1] == b'\n' {
        end -= 2;
    } else if end > body && is_line_end(s[end - 1]) {
        end -= 1;
    }
    let mut begin = end;
    while begin > body && !is_line_end(s[begin - 1]) {
        begin -= 1;
    }
    s[begin..end].iter().all(|&b| is_space_or_tab(b))
}

/// An ending written straight after a CR, or straight before an LF, would pair with it into
/// one CRLF and the reader would lose a line; CRLF pairs with neither, so it goes there.
fn append_eol(out: &mut Vec<u8>, eol: &[u8], lf_follows: bool) {
    let pairs = (eol == b"\n" && out.last() == Some(&b'\r')) || (eol == b"\r" && lf_follows);
    out.extend_from_slice(if pairs { b"\r\n" } else { eol });
}

fn append_line(out: &mut Vec<u8>, line: &[u8], eol: &[u8], after_terminated_line: bool, lf_follows: bool) {
    if after_terminated_line {
        out.extend_from_slice(line);
        append_eol(out, eol, lf_follows);
    } else {
        append_eol(out, eol, line.is_empty() && lf_follows);
        out.extend_from_slice(line);
    }
}

/// Applies a batch of edits to a canonical document's bytes and changes nothing else, as
/// core's `EditIni` does with the canonical occurrence rule: a repeated key's last
/// occurrence is replaced, a missing key goes after the last key line of its section's
/// last block (straight after the header when that block has none), and a missing
/// section is appended at the end after a blank line. A replacement keeps the key's
/// spelling, the white space around '=' and the line ending. New lines take the file's
/// most common ending, and a file whose last line has no ending still ends without one.
/// An absent file is empty bytes.
///
/// The whole batch is refused when the document starts with a UTF-16 byte order mark or
/// holds a NUL, or when an edit's key is absent and not to be inserted.
pub fn edit(original: &[u8], edits: &[Edit]) -> Result<Vec<u8>, EditError> {
    validate(edits)?;
    let s = original;
    if starts_with_utf16_mark(s) {
        return Err(EditError::Refused(Refusal::Utf16));
    }
    if let Some(nul) = s.iter().position(|&b| b == 0) {
        return Err(EditError::Refused(Refusal::NulByte { line: line_of_offset(s, nul) }));
    }
    let body = if s.starts_with(UTF8_MARK) { UTF8_MARK.len() } else { 0 };
    let (lines, eol) = split_lines(s, body);
    let placed = place(s, &lines, edits)?;

    let mut out = Vec::with_capacity(s.len() + 64 * edits.len());
    out.extend_from_slice(&s[..body]);
    for (i, line) in lines.iter().enumerate() {
        match placed.replacements[i] {
            Some(value) => {
                out.extend_from_slice(&s[line.begin..line.value_begin]);
                out.extend_from_slice(value.as_bytes());
                out.extend_from_slice(&s[line.content_end..line.end]);
            }
            None => out.extend_from_slice(&s[line.begin..line.end]),
        }
        let terminated = line.end != line.content_end;
        let lf_next = line.end < s.len() && s[line.end] == b'\n';
        let count = placed.insertions[i].len();
        for (k, inserted) in placed.insertions[i].iter().enumerate() {
            append_line(&mut out, inserted.as_bytes(), eol, terminated, k + 1 == count && lf_next);
        }
    }
    append_new_sections(&mut out, body, eol, &placed.new_sections);
    Ok(out)
}

/// Where a batch's edits go in a document's lines.
struct Placed<'a> {
    /// By line: the new value of a key line an edit replaces.
    replacements: Vec<Option<&'a str>>,
    /// By line: the key lines to write straight after it.
    insertions: Vec<Vec<String>>,
    /// The sections the document does not have, each with its key lines.
    new_sections: Vec<(&'a str, Vec<String>)>,
}

fn place<'a>(s: &[u8], lines: &[Line], edits: &[Edit<'a>]) -> Result<Placed<'a>, EditError> {
    let headers: Vec<usize> = (0..lines.len()).filter(|&i| lines[i].kind == LineKind::Section).collect();
    let mut owner: Vec<Option<usize>> = Vec::with_capacity(lines.len());
    let mut latest = None;
    for (i, line) in lines.iter().enumerate() {
        if line.kind == LineKind::Section {
            latest = Some(i);
        }
        owner.push(latest);
    }

    let mut replacements: Vec<Option<&str>> = vec![None; lines.len()];
    let mut insertions: Vec<Vec<String>> = vec![Vec::new(); lines.len()];
    let mut new_sections: Vec<(&str, Vec<String>)> = Vec::new();
    let refuse_key_not_found = |edit: &Edit| {
        Err(EditError::Refused(Refusal::KeyNotFound { section: edit.section.to_string(), key: edit.key.to_string() }))
    };

    for edit in edits {
        let names_section = |header: usize| {
            let h = &lines[header];
            h.named && eq_ignore_ascii_case(&s[h.name_begin..h.name_end], edit.section.as_bytes())
        };
        let matching: Vec<usize> = headers.iter().copied().filter(|&h| names_section(h)).collect();
        let (Some(&first_header), Some(&last_header)) = (matching.first(), matching.last()) else {
            if !edit.insert_if_absent {
                return refuse_key_not_found(edit);
            }
            let line = format!("{}={}", edit.key, edit.value);
            match new_sections.iter_mut().find(|(name, _)| name.eq_ignore_ascii_case(edit.section)) {
                Some((_, section_lines)) => section_lines.push(line),
                None => new_sections.push((edit.section, vec![line])),
            }
            continue;
        };

        let mut anchor = last_header;
        let mut last_key = None;
        for (i, line) in lines.iter().enumerate().skip(first_header + 1) {
            let header = owner[i].expect("a line below a header has an owner");
            if line.kind != LineKind::Key || !matching.contains(&header) {
                continue;
            }
            if header == last_header {
                anchor = i;
            }
            if eq_ignore_ascii_case(&s[line.name_begin..line.name_end], edit.key.as_bytes()) {
                last_key = Some(i);
            }
        }
        match last_key {
            Some(i) => replacements[i] = Some(edit.value),
            None if edit.insert_if_absent => insertions[anchor].push(format!("{}={}", edit.key, edit.value)),
            None => return refuse_key_not_found(edit),
        }
    }
    Ok(Placed { replacements, insertions, new_sections })
}

/// Writes the sections the document did not have at its end, after a blank line.
fn append_new_sections(out: &mut Vec<u8>, body: usize, eol: &[u8], new_sections: &[(&str, Vec<String>)]) {
    if new_sections.is_empty() {
        return;
    }
    let mut appended: Vec<String> = Vec::new();
    let empty = out.len() == body;
    if !empty && !last_line_is_blank(out.as_slice(), body) {
        appended.push(String::new());
    }
    for (i, (name, section_lines)) in new_sections.iter().enumerate() {
        if i > 0 {
            appended.push(String::new());
        }
        appended.push(format!("[{name}]"));
        appended.extend(section_lines.iter().cloned());
    }
    let terminated = empty || out.last().is_some_and(|&b| is_line_end(b));
    for (k, line) in appended.iter().enumerate() {
        let lf_follows = k + 1 < appended.len() && appended[k + 1].is_empty() && eol == b"\n";
        append_line(out, line.as_bytes(), eol, terminated, lf_follows);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set<'a>(section: &'a str, key: &'a str, value: &'a str) -> Edit<'a> {
        Edit { section, key, value, insert_if_absent: false }
    }

    fn unwritable(edits: &[Edit]) -> bool {
        matches!(edit(b"[General]\nA=1\n", edits), Err(EditError::Unwritable(_)))
    }

    #[test]
    fn edits_write_exactly_printable_ascii() {
        for b in 0u8..=0x7F {
            let printable = (0x20..=0x7E).contains(&b);
            let c = b as char;
            let value = format!("x{c}x");
            let key = format!("K{c}K");
            let section = format!("S{c}S");
            assert_eq!(unwritable(&[set("General", "A", &value)]), !printable, "value byte {b:#04X}");
            assert_eq!(unwritable(&[set("General", &key, "1")]), !printable || c == '=', "key byte {b:#04X}");
            assert_eq!(unwritable(&[set(&section, "A", "1")]), !printable || c == ']', "section byte {b:#04X}");
        }
        assert!(!unwritable(&[set("General", "A", "caf\u{e9}")]), "UTF-8 in a value");
        assert!(unwritable(&[set("General", "caf\u{e9}", "1")]), "UTF-8 in a key");
    }

    #[test]
    fn one_key_twice_in_a_batch_is_unwritable_whatever_its_case() {
        assert!(unwritable(&[set("General", "A", "1"), set("general", "a", "2")]));
        assert!(!unwritable(&[set("General", "A", "1"), set("Other", "A", "2")]));
        assert!(!unwritable(&[set("General", "A", "")]));
        assert!(!unwritable(&[set("General", "A", "x;y #1 \"q\" a=b")]));
    }

    #[test]
    fn no_edits_keep_the_bytes_and_still_refuse_an_unreadable_document() {
        let original = b"\xEF\xBB\xBF[General]\r\nA=1\nB = 2 ; c\r\x1A\x80";
        assert_eq!(edit(original, &[]).unwrap(), original);
        assert_eq!(edit(b"\xFF\xFE", &[]), Err(EditError::Refused(Refusal::Utf16)));
    }

    #[test]
    fn lookups_fold_only_ascii_letters() {
        let doc = parse(
            b"[General]\r\nToggleKey=End\r\n[]\r\nA=1\r\n[Caf\xC3\xA9]\r\n\xC3\xA9t\xC3\xA9=1\r\nToggleKey=Home\r\ntogglekey=Insert\r\n",
        );
        let toggle = doc.find("gEnErAl", "TOGGLEKEY").unwrap();
        assert_eq!((toggle.value.as_slice(), toggle.line), (&b"End"[..], 2));
        assert!(doc.find("General", "Toggle").is_none());
        assert!(doc.find("General", "ToggleKey ").is_none());
        assert!(doc.find_section("").is_none());
        assert!(doc.find_section("CAF\u{e9}").is_some());
        assert!(doc.find_section("CAF\u{c9}").is_none());
        let last = doc.find("caf\u{e9}", "ToggleKey").unwrap();
        assert_eq!((last.key.as_slice(), last.value.as_slice(), last.line), (&b"togglekey"[..], &b"Insert"[..], 8));
        assert_eq!(last.earlier_lines, vec![7]);
    }
}
