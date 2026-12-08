// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The value codecs of cameraunlock-core's canonical dialect (data/fixtures/canonical-ini/
//! README.md, codecs/ and keys/), and how a concept row of a game's own file reads through
//! them. The refusal texts are core's. The key table restates data/keys.json and the
//! mode mapping restates `preference_modes` in data/pipeline-conformance.json; the tests pin
//! both.

use super::ini::{trim, CanonicalIni};
use super::keys::{KEYS, MODIFIERS, MODIFIER_KEYS};

/// The value that leaves a concept row at its default.
pub const DEFAULT_TOKEN: &str = "default";

/// What a game's own file holds for a concept row.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Raw<T> {
    Value(T),
    /// The value is `default` in any ASCII case, and nothing else.
    Default,
    /// The row is there and its codec refuses the value, for this reason.
    Invalid(String),
    Missing,
}

/// A concept row of a game's own file, where `default` is the token. Only concept
/// rows take it: a game's own rows can hold the word as data, so they are never read through
/// this. Defaults.ini is never read through this either, because there `default` is a value
/// the codec refuses.
pub fn game_row<T>(
    doc: &CanonicalIni,
    section: &str,
    key: &str,
    read: impl FnOnce(&[u8]) -> Result<T, String>,
) -> Raw<T> {
    match doc.find(section, key) {
        None => Raw::Missing,
        Some(found) if found.value.eq_ignore_ascii_case(DEFAULT_TOKEN.as_bytes()) => Raw::Default,
        Some(found) => read(&found.value).map_or_else(Raw::Invalid, Raw::Value),
    }
}

pub fn read_bool(value: &[u8]) -> Result<bool, String> {
    const TRUE: [&[u8]; 4] = [b"true", b"1", b"yes", b"on"];
    const FALSE: [&[u8]; 4] = [b"false", b"0", b"no", b"off"];
    if TRUE.iter().any(|t| value.eq_ignore_ascii_case(t)) {
        Ok(true)
    } else if FALSE.iter().any(|f| value.eq_ignore_ascii_case(f)) {
        Ok(false)
    } else {
        Err("expected true or false".to_string())
    }
}

pub fn write_bool(value: bool) -> &'static str {
    if value {
        "true"
    } else {
        "false"
    }
}

/// A 32-bit signed whole number within an inclusive range. Reads `-?[0-9]+`, leading zeros
/// and `-0` included; writes decimal with `-` only when negative and no leading zeros.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IntCodec {
    min: i32,
    max: i32,
}

impl IntCodec {
    #[cfg(test)]
    pub const ANY: IntCodec = IntCodec { min: i32::MIN, max: i32::MAX };

    pub fn new(min: i32, max: i32) -> IntCodec {
        assert!(min <= max, "an int range needs min not above max");
        IntCodec { min, max }
    }

    pub fn read(self, value: &[u8]) -> Result<i32, String> {
        let digits = value.strip_prefix(b"-").unwrap_or(value);
        if digits.is_empty() || !digits.iter().all(u8::is_ascii_digit) {
            return Err(self.expectation());
        }
        let first = digits.iter().position(|&b| b != b'0').unwrap_or(digits.len());
        let significant = &digits[first..];
        if significant.len() > 10 {
            return Err(self.expectation());
        }
        let magnitude = significant.iter().fold(0i64, |n, &d| n * 10 + i64::from(d - b'0'));
        let number = if digits.len() < value.len() { -magnitude } else { magnitude };
        if number < i64::from(self.min) || number > i64::from(self.max) {
            return Err(self.expectation());
        }
        Ok(number as i32)
    }

    pub fn write(self, value: i32) -> String {
        assert!(
            (self.min..=self.max).contains(&value),
            "{value} is outside {} to {} and would not read back",
            self.min,
            self.max
        );
        value.to_string()
    }

    /// `write` for a value that may be outside the range, which is refused with the text
    /// `read` gives.
    pub fn try_write(self, value: i32) -> Result<String, String> {
        if (self.min..=self.max).contains(&value) {
            Ok(self.write(value))
        } else {
            Err(self.expectation())
        }
    }

    fn expectation(self) -> String {
        format!("expected a whole number from {} to {}", self.min, self.max)
    }
}

/// An IEEE 754 binary32 value within an inclusive range, read with correct rounding from
/// `-?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?` and written in the shortest `%g` form that reads
/// back to the same bits.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct FloatCodec {
    min: f32,
    max: f32,
}

impl FloatCodec {
    #[cfg(test)]
    pub const ANY: FloatCodec = FloatCodec { min: f32::MIN, max: f32::MAX };

    pub fn new(min: f32, max: f32) -> FloatCodec {
        assert!(
            min.is_finite() && max.is_finite() && min <= max,
            "a float range needs finite bounds with min not above max"
        );
        FloatCodec { min, max }
    }

    pub fn read(self, value: &[u8]) -> Result<f32, String> {
        let full_range = self.min.to_bits() == f32::MIN.to_bits() && self.max.to_bits() == f32::MAX.to_bits();
        if !matches_number_grammar(value) {
            return Err(if full_range {
                "expected a number such as 1.0, 0.15 or 1e-05".to_string()
            } else {
                self.range_expectation()
            });
        }
        let text = std::str::from_utf8(value).expect("the number grammar is ASCII");
        let number: f32 = text.parse().unwrap_or_else(|e| panic!("'{text}', which the number grammar allows: {e}"));
        let mantissa_is_zero =
            value.iter().take_while(|&&b| b != b'e' && b != b'E').all(|&b| !b.is_ascii_digit() || b == b'0');
        if number.is_infinite() {
            return Err(self.range_expectation());
        }
        if number == 0.0 && !mantissa_is_zero {
            return Err(if self.min > 0.0 || self.max < 0.0 {
                self.range_expectation()
            } else {
                "expected 0.0 or a number no closer to zero than 1e-45".to_string()
            });
        }
        if number < self.min || number > self.max {
            return Err(self.range_expectation());
        }
        // Checked again as a double, because a game binds the row to either. 1.00000001 is
        // above 1.0 as a double and rounds to exactly 1.0 as a float, so the float check alone
        // accepts a value half the fleet refuses - and the player is told nothing. Not for the
        // full range, whose bounds are the float type's own: a double just past f32::MAX is a
        // float at f32::MAX, and refusing it would refuse the largest value the row can hold.
        if !full_range {
            let wide: f64 = text.parse().unwrap_or_else(|e| panic!("'{text}', which the number grammar allows: {e}"));
            if wide < f64::from(self.min) || wide > f64::from(self.max) {
                return Err(self.range_expectation());
            }
        }
        Ok(number)
    }

    pub fn write(self, value: f32) -> String {
        assert!(
            value.is_finite() && value >= self.min && value <= self.max,
            "{value} is not finite or is outside {} to {}, and would not read back",
            write_finite(self.min),
            write_finite(self.max)
        );
        write_finite(value)
    }

    /// `write` for a value that may be outside the range or not finite, which is refused with
    /// the range text `read` gives.
    pub fn try_write(self, value: f32) -> Result<String, String> {
        if value.is_finite() && value >= self.min && value <= self.max {
            Ok(self.write(value))
        } else {
            Err(self.range_expectation())
        }
    }

    fn range_expectation(self) -> String {
        format!("expected a number from {} to {}", write_finite(self.min), write_finite(self.max))
    }
}

fn matches_number_grammar(text: &[u8]) -> bool {
    fn digits(text: &[u8], from: usize) -> usize {
        text[from..].iter().position(|b| !b.is_ascii_digit()).map_or(text.len(), |n| from + n)
    }
    let mut i = usize::from(text.first() == Some(&b'-'));
    let end = digits(text, i);
    if end == i {
        return false;
    }
    i = end;
    if text.get(i) == Some(&b'.') {
        let end = digits(text, i + 1);
        if end == i + 1 {
            return false;
        }
        i = end;
    }
    if matches!(text.get(i), Some(b'e' | b'E')) {
        i += 1;
        if matches!(text.get(i), Some(b'+' | b'-')) {
            i += 1;
        }
        let end = digits(text, i);
        if end == i {
            return false;
        }
        i = end;
    }
    i == text.len()
}

/// Among `%.1g` to `%.9g`, the texts that read back to the same bits: the one with the
/// smallest precision that has no exponent, else the one with the smallest precision, with
/// `.0` appended when it has neither `.` nor `e`.
fn write_finite(value: f32) -> String {
    let reads_back = |text: &str| text.parse::<f32>().map(f32::to_bits) == Ok(value.to_bits());
    let texts: Vec<String> =
        (1..=9).map(|precision| general(value, precision)).filter(|text| reads_back(text)).collect();
    let mut chosen = texts
        .iter()
        .find(|text| !text.contains('e'))
        .or(texts.first())
        .unwrap_or_else(|| panic!("no %.Ng text of {value:e} reads back to its bits"))
        .clone();
    if !chosen.contains('.') && !chosen.contains('e') {
        chosen.push_str(".0");
    }
    chosen
}

/// C's `%.{precision}g` in the C locale.
fn general(value: f32, precision: usize) -> String {
    fn without_trailing_zeros(text: &str) -> &str {
        if text.contains('.') {
            text.trim_end_matches('0').trim_end_matches('.')
        } else {
            text
        }
    }
    let scientific = format!("{:.*e}", precision - 1, value);
    let (mantissa, exponent) = scientific.split_once('e').expect("{:e} writes an exponent");
    let exponent: i32 = exponent.parse().expect("{:e} writes a decimal exponent");
    if exponent < -4 || exponent >= precision as i32 {
        let sign = if exponent < 0 { '-' } else { '+' };
        format!("{}e{sign}{:02}", without_trailing_zeros(mantissa), exponent.abs())
    } else {
        let fixed = format!("{:.*}", (precision as i32 - 1 - exponent) as usize, value);
        without_trailing_zeros(&fixed).to_string()
    }
}

/// The key of a binding: an index into `KEYS`, or a virtual-key code no name has.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HotkeyKey {
    Named(usize),
    Code(u8),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Binding {
    /// Bit i set for `MODIFIERS[i]`.
    pub modifiers: u8,
    pub key: HotkeyKey,
}

/// A Ctrl, Shift or Alt key: a modifier's own code or either side of one, which no binding
/// holds as its key. Such a key goes down before the key a chord holds it with, so bound alone
/// it would fire whenever a player starts a chord with it.
pub fn is_modifier_key(key: HotkeyKey) -> bool {
    match key {
        HotkeyKey::Named(index) => MODIFIER_KEYS.iter().any(|(_, sides)| sides.contains(&KEYS[index].name)),
        HotkeyKey::Code(code) => MODIFIER_KEYS.iter().any(|&(vk, _)| vk == code),
    }
}

fn quote(bytes: &[u8]) -> String {
    format!("'{}'", String::from_utf8_lossy(bytes))
}

fn modifier_index(token: &[u8]) -> Option<usize> {
    MODIFIERS.iter().position(|m| token.eq_ignore_ascii_case(m.as_bytes()))
}

fn key_index(token: &[u8]) -> Option<usize> {
    KEYS.iter()
        .position(|k| token.eq_ignore_ascii_case(k.name.as_bytes()))
        .or_else(|| KEYS.iter().position(|k| k.aliases.iter().any(|a| token.eq_ignore_ascii_case(a.as_bytes()))))
}

/// A key as core's C++ `ParseKeyBindings` reads it, the reader every Headstart backend uses: a
/// name with a Windows virtual-key code, or a `0x` code.
fn read_key(token: &[u8]) -> Result<HotkeyKey, String> {
    let is_code = token.len() >= 2 && token[0] == b'0' && matches!(token[1], b'x' | b'X');
    if is_code {
        let digits = &token[2..];
        let code = std::str::from_utf8(digits)
            .ok()
            .filter(|d| (1..=2).contains(&d.len()) && d.bytes().all(|b| b.is_ascii_hexdigit()))
            .and_then(|d| u8::from_str_radix(d, 16).ok())
            .filter(|&c| (0x01..=0xFE).contains(&c))
            .ok_or_else(|| {
                format!("{} is not a code from 0x01 to 0xFE: expected 0x and one or two hex digits", quote(token))
            })?;
        return Ok(KEYS.iter().position(|k| k.vk == Some(code)).map_or(HotkeyKey::Code(code), HotkeyKey::Named));
    }
    match key_index(token) {
        None => Err(format!(
            "{} is not a key name: expected a name such as End, F9 or A, or a code from 0x01 to 0xFE",
            quote(token)
        )),
        Some(index) if KEYS[index].vk.is_none() => Err(format!(
            "{} has no Windows key code: expected a keyboard key name, or a code from 0x01 to 0xFE",
            quote(token)
        )),
        Some(index) => Ok(HotkeyKey::Named(index)),
    }
}

/// One item of a hotkey list, trimmed and not empty: its modifiers and its key.
fn read_binding(item: &[u8]) -> Result<Binding, String> {
    let malformed =
        || format!("{}: expected Ctrl, Shift or Alt before each '+' and one key after the last", quote(item));
    let tokens: Vec<&[u8]> = item.split(|&b| b == b'+').collect();
    let (key, modifier_tokens) = tokens.split_last().expect("split yields a token");
    let mut modifiers = 0u8;
    for token in modifier_tokens {
        let index = modifier_index(trim(token)).ok_or_else(malformed)?;
        if modifiers & (1 << index) != 0 {
            return Err(format!(
                "{} names {} twice: expected each modifier at most once",
                quote(item),
                MODIFIERS[index]
            ));
        }
        modifiers |= 1 << index;
    }
    let key = trim(key);
    if key.is_empty() {
        return Err(malformed());
    }
    if modifier_index(key).is_some() {
        return Err(format!("{} has no key: expected a key after the modifiers", quote(item)));
    }
    let binding = Binding { modifiers, key: read_key(key)? };
    if is_modifier_key(binding.key) {
        return Err(format!(
            "{} is a Ctrl, Shift or Alt key: expected a key such as End, F9 or A, with Ctrl, Shift or Alt before it",
            quote(key)
        ));
    }
    Ok(binding)
}

/// A hotkey list. Empty after trimming spaces and tabs is the empty list, unbound. Otherwise
/// items split at `,`, each trimmed and non-empty; an item is `Ctrl`, `Shift` and `Alt`, each
/// at most once in any order, joined by `+` to one key, which is never a Ctrl, Shift or Alt key
/// (`is_modifier_key`). Names read ASCII case-insensitively, and a list naming one binding twice
/// is refused.
pub fn read_hotkeys(value: &[u8]) -> Result<Vec<Binding>, String> {
    let whole = trim(value);
    let mut bindings = Vec::new();
    if whole.is_empty() {
        return Ok(bindings);
    }
    for (n, item) in value.split(|&b| b == b',').enumerate() {
        let item = trim(item);
        if item.is_empty() {
            return Err(format!(
                "item {} of {} is empty: expected a key such as End or Ctrl+Shift+Y between commas",
                n + 1,
                quote(whole)
            ));
        }
        let binding = read_binding(item)?;
        if bindings.contains(&binding) {
            return Err(format!("{} is listed twice: expected each binding once", quote(item)));
        }
        bindings.push(binding);
    }
    Ok(bindings)
}

/// The canonical text: modifiers as `Ctrl+Shift+Alt+` in that order, a key as `KEYS` names
/// it, a code as `0x` and upper-case hex without padding, items joined by `, `.
pub fn write_hotkeys(bindings: &[Binding]) -> String {
    let mut items = Vec::with_capacity(bindings.len());
    for (n, binding) in bindings.iter().enumerate() {
        assert!(!bindings[..n].contains(binding), "binding {} repeats an earlier one", n + 1);
        assert!(
            !is_modifier_key(binding.key),
            "binding {} binds {}, a Ctrl, Shift or Alt key, which a binding names only before its key",
            n + 1,
            match binding.key {
                HotkeyKey::Named(index) => KEYS[index].name.to_string(),
                HotkeyKey::Code(code) => format!("0x{code:X}"),
            }
        );
        assert!(
            binding.modifiers < 1 << MODIFIERS.len(),
            "modifier bits {:#b} are not a set of Ctrl, Shift and Alt",
            binding.modifiers
        );
        let mut item: String = MODIFIERS
            .iter()
            .enumerate()
            .filter(|(i, _)| binding.modifiers & (1 << i) != 0)
            .map(|(_, m)| format!("{m}+"))
            .collect();
        match binding.key {
            HotkeyKey::Named(index) => item.push_str(KEYS[index].name),
            HotkeyKey::Code(code) => {
                assert!(
                    (0x01..=0xFE).contains(&code) && KEYS.iter().all(|k| k.vk != Some(code)),
                    "{code:#04X} is not a code from 0x01 to 0xFE that no key name has"
                );
                item.push_str(&format!("0x{code:X}"));
            }
        }
        items.push(item);
    }
    items.join(", ")
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TrackingMode {
    Both,
    Rotation,
    Position,
}

impl TrackingMode {
    pub const ALL: [TrackingMode; 3] = [TrackingMode::Both, TrackingMode::Rotation, TrackingMode::Position];

    /// The name `preference_modes` gives the mode.
    pub fn name(self) -> &'static str {
        match self {
            TrackingMode::Both => "both",
            TrackingMode::Rotation => "rotation",
            TrackingMode::Position => "position",
        }
    }

    /// `(RotationEnabled, PositionEnabled)`.
    pub fn encode(self) -> (bool, bool) {
        match self {
            TrackingMode::Both => (true, true),
            TrackingMode::Rotation => (true, false),
            TrackingMode::Position => (false, true),
        }
    }

    /// None for a pair no mode writes, false/false included.
    pub fn decode(rotation: bool, position: bool) -> Option<TrackingMode> {
        TrackingMode::ALL.into_iter().find(|mode| mode.encode() == (rotation, position))
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AimMode {
    SightsLocked,
    FreeLookMarker,
    TrueFreeLook,
    StockSights,
}

impl AimMode {
    /// In the order the aim mode hotkey steps through them.
    pub const ALL: [AimMode; 4] =
        [AimMode::SightsLocked, AimMode::FreeLookMarker, AimMode::TrueFreeLook, AimMode::StockSights];

    pub fn name(self) -> &'static str {
        match self {
            AimMode::SightsLocked => "sightsLocked",
            AimMode::FreeLookMarker => "freeLookMarker",
            AimMode::TrueFreeLook => "trueFreeLook",
            AimMode::StockSights => "stockSights",
        }
    }

    /// `(TrueFreeLook, FreeLookMarker, StockSights)`, as a mod's aim mode hotkey saves the mode.
    pub fn encode(self) -> (bool, bool, bool) {
        match self {
            AimMode::SightsLocked => (false, false, false),
            AimMode::FreeLookMarker => (true, true, false),
            AimMode::TrueFreeLook => (true, false, false),
            AimMode::StockSights => (false, false, true),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::ini;
    use super::*;

    fn raw_bool(file: &str, key: &str) -> Raw<bool> {
        let doc = ini::parse(file.as_bytes());
        game_row(&doc, "General", key, read_bool)
    }

    #[test]
    fn default_is_the_whole_trimmed_value_in_any_ascii_case() {
        let file = "[CameraUnlock]\r\nConfigFormat=1\r\n[General]\r\nA=default\r\nB=Default\r\nC=DEFAULT\r\nD= \tdefault\t \r\nE=default ; note\r\nF=\"default\"\r\nG=defaults\r\nH=false\r\nI=maybe\r\n";
        for key in ["A", "B", "C", "D"] {
            assert_eq!(raw_bool(file, key), Raw::Default, "{key}");
        }
        for key in ["E", "F", "G", "I"] {
            assert_eq!(raw_bool(file, key), Raw::Invalid("expected true or false".to_string()), "{key}");
        }
        assert_eq!(raw_bool(file, "H"), Raw::Value(false));
        assert_eq!(raw_bool(file, "J"), Raw::Missing);
    }

    #[test]
    fn default_is_the_token_whatever_the_codec() {
        let doc = ini::parse(
            b"[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=DeFaUlT\r\n[Hotkeys]\r\nToggleKey=default\r\n",
        );
        let port = |v: &[u8]| IntCodec::new(1, 65535).read(v);
        let keys = |v: &[u8]| read_hotkeys(v);
        assert_eq!(game_row(&doc, "Network", "UdpPort", port), Raw::Default);
        assert_eq!(game_row(&doc, "Hotkeys", "ToggleKey", keys), Raw::Default);
    }

    #[test]
    fn a_refused_value_carries_the_codec_reason() {
        let doc = ini::parse(b"[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=0\r\n");
        let port = |v: &[u8]| IntCodec::new(1, 65535).read(v);
        assert_eq!(
            game_row(&doc, "Network", "UdpPort", port),
            Raw::Invalid("expected a whole number from 1 to 65535".to_string())
        );
    }

    #[test]
    fn only_a_code_no_name_has_is_written_as_a_code() {
        let end = KEYS.iter().position(|k| k.name == "End").unwrap();
        assert_eq!(
            write_hotkeys(&[
                Binding { modifiers: 0b011, key: HotkeyKey::Named(end) },
                Binding { modifiers: 0b100, key: HotkeyKey::Code(0xBA) },
            ]),
            "Ctrl+Shift+End, Alt+0xBA"
        );
        let named_code =
            std::panic::catch_unwind(|| write_hotkeys(&[Binding { modifiers: 0, key: HotkeyKey::Code(0x23) }]));
        assert!(named_code.is_err(), "0x23 is End and is written as End");
    }

    #[test]
    fn a_ctrl_shift_or_alt_key_is_never_written() {
        let left_shift = KEYS.iter().position(|k| k.name == "LeftShift").unwrap();
        for (key, spelled) in [(HotkeyKey::Named(left_shift), "LeftShift"), (HotkeyKey::Code(0x11), "0x11")] {
            let written = std::panic::catch_unwind(|| write_hotkeys(&[Binding { modifiers: 0b001, key }]));
            let message = written.expect_err(spelled);
            assert_eq!(
                message.downcast_ref::<String>().map(String::as_str),
                Some(
                    format!(
                        "binding 1 binds {spelled}, a Ctrl, Shift or Alt key, which a binding names only before its key"
                    )
                    .as_str()
                )
            );
        }
    }

    #[test]
    fn a_ctrl_shift_or_alt_key_is_refused_with_the_key_as_the_value_spells_it() {
        assert_eq!(
            read_hotkeys(b"End, Ctrl + rightALT"),
            Err("'rightALT' is a Ctrl, Shift or Alt key: expected a key such as End, F9 or A, with Ctrl, Shift or Alt before it".to_string())
        );
        assert_eq!(
            read_hotkeys(b"0x12"),
            Err("'0x12' is a Ctrl, Shift or Alt key: expected a key such as End, F9 or A, with Ctrl, Shift or Alt before it".to_string())
        );
    }

    #[test]
    fn writes_the_two_floats_codecs_cases_leaves_out() {
        // 3451485.25, a tie at the last digit, and 1234.5677490234375, which .NET Framework
        // writes against the rule, so the fixture README keeps them to each language's tests.
        assert_eq!(FloatCodec::ANY.write(f32::from_bits(0x4A52A975)), "3451485.2");
        assert_eq!(FloatCodec::ANY.write(f32::from_bits(0x449A522B)), "1234.5677");
    }

    #[test]
    fn a_value_outside_the_range_is_never_written() {
        assert!(std::panic::catch_unwind(|| IntCodec::new(1, 65535).write(0)).is_err());
        assert!(std::panic::catch_unwind(|| FloatCodec::new(0.0, 1.0).write(1.5)).is_err());
        assert!(std::panic::catch_unwind(|| FloatCodec::ANY.write(f32::NAN)).is_err());
        assert_eq!(FloatCodec::new(0.0, 10.0).write(0.3), "0.3");
    }

    #[test]
    fn try_write_refuses_with_the_read_text() {
        let port = IntCodec::new(1, 65535);
        assert_eq!(port.try_write(4242), Ok("4242".to_string()));
        assert_eq!(port.try_write(0), port.read(b"0").map(|n| n.to_string()));
        let limit = FloatCodec::new(0.0, 10.0);
        assert_eq!(limit.try_write(0.3), Ok("0.3".to_string()));
        for refused in [10.5, -0.5, f32::NAN, f32::INFINITY] {
            assert_eq!(limit.try_write(refused), Err("expected a number from 0.0 to 10.0".to_string()), "{refused}");
        }
    }
}
