// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The text players read, from locales/, which the window reads too. What a player is told is a
//! `Msg`: a key and what fills it in. The window says it in the player's language; written out
//! with `Display`, for a log or headstart-cli, it is in English.

use std::collections::BTreeMap;
use std::sync::OnceLock;

use serde::{Deserialize, Serialize};

mod files {
    include!(concat!(env!("OUT_DIR"), "/locales.rs"));
}

/// The stretched, accented English a development build offers to find untranslated text and
/// layouts that break.
pub const PSEUDO: &str = "en-XA";

#[derive(Debug, Deserialize)]
pub struct Language {
    pub code: String,
    /// The language in itself.
    pub name: String,
    plural: Plural,
}

/// How a language picks the form of a word for a whole number, by CLDR's rules.
#[derive(Debug, Clone, Copy, Deserialize)]
#[serde(rename_all = "kebab-case")]
enum Plural {
    Other,
    OneOther,
    ZeroOneOther,
    EastSlavic,
    Polish,
    Czech,
}

impl Plural {
    fn form(self, n: i64) -> &'static str {
        let n = n.unsigned_abs();
        let (tens, hundreds) = (n % 10, n % 100);
        let teen = (11..=14).contains(&hundreds);
        match self {
            Plural::Other => "other",
            Plural::OneOther if n == 1 => "one",
            Plural::ZeroOneOther if n <= 1 => "one",
            Plural::OneOther | Plural::ZeroOneOther => "other",
            Plural::EastSlavic if tens == 1 && hundreds != 11 => "one",
            Plural::Polish if n == 1 => "one",
            Plural::EastSlavic | Plural::Polish if (2..=4).contains(&tens) && !teen => "few",
            Plural::EastSlavic | Plural::Polish => "many",
            Plural::Czech if n == 1 => "one",
            Plural::Czech if (2..=4).contains(&n) => "few",
            Plural::Czech => "other",
        }
    }
}

#[derive(Debug, Deserialize)]
#[serde(untagged)]
enum Text {
    Plain(String),
    Counted(BTreeMap<String, String>),
}

#[derive(Deserialize)]
struct Safety {
    keys: Vec<String>,
    /// By language, the safety text a native speaker has checked.
    reviewed: BTreeMap<String, BTreeMap<String, String>>,
}

struct Locales {
    languages: Vec<Language>,
    texts: BTreeMap<String, BTreeMap<String, Text>>,
    safety: Safety,
}

fn locales() -> &'static Locales {
    static L: OnceLock<Locales> = OnceLock::new();
    L.get_or_init(|| {
        let file = |name: &str| {
            files::FILES.iter().find(|(n, _)| *n == name).map(|(_, text)| *text).unwrap_or_else(|| panic!("locales/{name}.json is missing"))
        };
        let languages: Vec<Language> = serde_json::from_str(file("languages")).expect("locales/languages.json reads");
        let texts = languages
            .iter()
            .map(|l| (l.code.clone(), serde_json::from_str(file(&l.code)).unwrap_or_else(|e| panic!("locales/{}.json: {e}", l.code))))
            .collect();
        Locales { languages, texts, safety: serde_json::from_str(file("safety")).expect("locales/safety.json reads") }
    })
}

/// Every language Headstart is in, English first.
pub fn languages() -> &'static [Language] {
    &locales().languages
}

/// The language `code` names, if Headstart is in it.
pub fn language(code: &str) -> Option<&'static Language> {
    languages().iter().find(|l| l.code == code)
}

pub fn english() -> &'static Language {
    language("en").expect("languages.json lists English")
}

/// The language Headstart shows for an operating system set to `tag` ("zh-Hant-HK", "pt_PT.UTF-8").
pub fn for_system(tag: &str) -> &'static Language {
    let tag = tag.split(['.', '@']).next().unwrap_or_default().replace('_', "-");
    let mut parts = tag.split('-');
    let primary = parts.next().unwrap_or_default().to_ascii_lowercase();
    let rest: Vec<String> = parts.map(str::to_ascii_lowercase).collect();
    if primary == "zh" {
        let has = |p: &str| rest.iter().any(|r| r == p);
        let traditional = !has("hans") && ["hant", "tw", "hk", "mo"].iter().any(|p| has(p));
        return language(if traditional { "zh-TW" } else { "zh-CN" }).expect("languages.json lists both Chinese languages");
    }
    languages().iter().find(|l| l.code.split('-').next() == Some(primary.as_str())).unwrap_or_else(english)
}

/// The language the operating system shows its own windows in.
#[cfg(windows)]
pub fn system_tag() -> String {
    use windows_sys::Win32::Globalization::{GetUserPreferredUILanguages, MUI_LANGUAGE_NAME};
    let (mut count, mut len) = (0u32, 0u32);
    // SAFETY: with no buffer it only writes the length needed.
    if unsafe { GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &mut count, std::ptr::null_mut(), &mut len) } == 0 {
        return "en".into();
    }
    let mut buf = vec![0u16; len as usize];
    // SAFETY: `buf` is writable for `len`.
    if unsafe { GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &mut count, buf.as_mut_ptr(), &mut len) } == 0 {
        return "en".into();
    }
    String::from_utf16_lossy(buf.split(|&c| c == 0).next().unwrap_or_default())
}

#[cfg(not(windows))]
pub fn system_tag() -> String {
    let set = |name: &str| std::env::var(name).ok().filter(|v| !v.is_empty());
    let locale = set("LC_ALL").or_else(|| set("LC_MESSAGES")).or_else(|| set("LANG")).unwrap_or_default();
    if matches!(locale.split('.').next(), None | Some("" | "C" | "POSIX")) {
        return "en".into();
    }
    set("LANGUAGE").and_then(|l| l.split(':').next().filter(|p| !p.is_empty()).map(str::to_string)).unwrap_or(locale)
}

/// What fills a message in: text as it is, a count, or another message.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(untagged)]
pub enum Arg {
    Text(String),
    Count(i64),
    Said(Box<Msg>),
}

impl From<String> for Arg {
    fn from(t: String) -> Arg {
        Arg::Text(t)
    }
}

impl From<&String> for Arg {
    fn from(t: &String) -> Arg {
        Arg::Text(t.clone())
    }
}

impl From<&str> for Arg {
    fn from(t: &str) -> Arg {
        Arg::Text(t.to_string())
    }
}

impl From<usize> for Arg {
    fn from(n: usize) -> Arg {
        Arg::Count(n as i64)
    }
}

impl From<Msg> for Arg {
    fn from(m: Msg) -> Arg {
        Arg::Said(Box::new(m))
    }
}

/// Something a player is told: a key in locales/, what fills its placeholders, and, for a rare
/// technical problem, the English behind it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Msg {
    pub key: &'static str,
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    pub args: BTreeMap<&'static str, Arg>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub detail: Option<String>,
}

/// `msg!("port.in_use", port = 4242.to_string())`
#[macro_export]
macro_rules! msg {
    ($key:literal $(, $name:ident = $value:expr)* $(,)?) => {{
        #[allow(unused_mut)]
        let mut m = $crate::locale::Msg::new($key);
        $(m.args.insert(stringify!($name), $crate::locale::Arg::from($value));)*
        m
    }};
}

/// The key of a technical problem with no sentence of its own.
const OTHER: &str = "error.other";

impl Msg {
    pub fn new(key: &'static str) -> Msg {
        Msg { key, args: BTreeMap::new(), detail: None }
    }

    /// The same with the English behind it.
    pub fn because(mut self, detail: impl ToString) -> Msg {
        self.detail = Some(detail.to_string());
        self
    }

    /// This message as the reason in a longer one: `with` it, or for a technical problem with no
    /// sentence of its own `alone` with its English as the detail.
    pub fn within(self, alone: Msg, with: impl FnOnce(Msg) -> Msg) -> Msg {
        if self.key == OTHER {
            return Msg { detail: self.detail, ..alone };
        }
        with(self)
    }

    /// The message in `lang`, without its English detail.
    pub fn sentence(&self, lang: &Language) -> String {
        let count = match self.args.get("count") {
            Some(Arg::Count(n)) => Some(*n),
            _ => None,
        };
        let text = text(&lang.code, self.key, lang.plural, count);
        fill(text, |name| match self.args.get(name) {
            Some(Arg::Text(t)) => t.clone(),
            Some(Arg::Count(n)) => n.to_string(),
            Some(Arg::Said(m)) => m.said(lang),
            None => panic!("the message {} was given no {name}", self.key),
        })
    }

    /// The message in `lang`, and its English detail.
    pub fn said(&self, lang: &Language) -> String {
        match &self.detail {
            None => self.sentence(lang),
            Some(d) if self.key == OTHER && lang.code == "en" => d.clone(),
            Some(d) => format!("{} ({d})", self.sentence(lang)),
        }
    }

    /// Safety text no native speaker of `lang` has checked, which is shown with the English below it.
    pub fn unreviewed(&self, lang: &Language) -> bool {
        let s = &locales().safety;
        let own = lang.code != "en" && s.keys.iter().any(|k| k == self.key) && !s.reviewed.get(&lang.code).is_some_and(|r| r.contains_key(self.key));
        own || self.args.values().any(|a| matches!(a, Arg::Said(m) if m.unreviewed(lang)))
    }
}

fn text<'a>(code: &str, key: &str, plural: Plural, count: Option<i64>) -> &'a str {
    match locales().texts[code].get(key) {
        Some(Text::Plain(t)) => t,
        Some(Text::Counted(forms)) => {
            let form = plural.form(count.unwrap_or_else(|| panic!("the message {key} was given no count")));
            forms.get(form).unwrap_or_else(|| panic!("locales/{code}.json has no \"{form}\" form of {key}"))
        }
        None => panic!("locales/{code}.json has no {key}"),
    }
}

fn fill(text: &str, value: impl Fn(&str) -> String) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some((before, after)) = rest.split_once('{') {
        let (name, after) = after.split_once('}').unwrap_or_else(|| panic!("{text:?} has an unclosed placeholder"));
        out.push_str(before);
        out.push_str(&value(name));
        rest = after;
    }
    out.push_str(rest);
    out
}

impl std::fmt::Display for Msg {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.said(english()))
    }
}

/// A technical problem, in English.
impl From<String> for Msg {
    fn from(detail: String) -> Msg {
        Msg::new(OTHER).because(detail)
    }
}

impl From<&str> for Msg {
    fn from(detail: &str) -> Msg {
        Msg::new(OTHER).because(detail)
    }
}

impl From<crate::Error> for Msg {
    fn from(e: crate::Error) -> Msg {
        match e {
            crate::Error::FlatpakClosed { app, .. } => crate::msg!("enable.flatpak_closed", app = app_name(&app)),
            e => Msg::new(OTHER).because(e),
        }
    }
}

/// A Flatpak app by the name players know it by, where that is known, else by its id.
pub fn app_name(id: &str) -> &str {
    match id {
        "com.valvesoftware.Steam" => "Steam",
        id => id,
    }
}

impl From<Msg> for String {
    fn from(m: Msg) -> String {
        m.to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_system_language_picks_headstart_s() {
        for (tag, code) in [
            ("en-GB", "en"), ("zh-CN", "zh-CN"), ("zh-Hans-HK", "zh-CN"), ("zh-SG", "zh-CN"), ("zh", "zh-CN"),
            ("zh-Hant", "zh-TW"), ("zh-TW", "zh-TW"), ("zh-HK", "zh-TW"), ("zh-MO", "zh-TW"), ("zh-Hant-MY", "zh-TW"), ("zh_TW.UTF-8", "zh-TW"),
            ("es-MX", "es"), ("es-419", "es"), ("pt-PT", "pt-BR"), ("pt", "pt-BR"), ("uk-UA", "uk"), ("de_AT@euro", "de"),
            ("nl-NL", "en"), ("sr-Latn-RS", "en"), ("", "en"), ("C", "en"),
        ] {
            assert_eq!(for_system(tag).code, code, "{tag}");
        }
        assert!(!system_tag().is_empty());
    }

    #[test]
    fn whole_numbers_take_the_forms_cldr_gives_them() {
        let forms = |code: &str, ns: &[i64]| ns.iter().map(|&n| language(code).unwrap().plural.form(n)).collect::<Vec<_>>();
        for code in ["ru", "uk"] {
            assert_eq!(forms(code, &[0, 1, 2, 5, 11, 12, 14, 21, 22, 25, 111, 112, 121]), ["many", "one", "few", "many", "many", "many", "many", "one", "few", "many", "many", "many", "one"]);
        }
        assert_eq!(forms("pl", &[0, 1, 2, 5, 12, 21, 22, 112]), ["many", "one", "few", "many", "many", "many", "few", "many"]);
        assert_eq!(forms("cs", &[0, 1, 2, 4, 5, 22]), ["other", "one", "few", "few", "other", "other"]);
        assert_eq!(forms("fr", &[0, 1, 2]), ["one", "one", "other"]);
        assert_eq!(forms("pt-BR", &[0, 1, 2]), ["one", "one", "other"]);
        assert_eq!(forms("de", &[0, 1, 2]), ["other", "one", "other"]);
        assert_eq!(forms("ja", &[0, 1, 2]), ["other", "other", "other"]);
    }

    #[test]
    fn a_technical_problem_reads_as_itself_in_english_and_below_a_sentence_elsewhere() {
        let m = Msg::from("opening x: denied");
        assert_eq!(m.to_string(), "opening x: denied");
        assert_eq!(m.said(english()), "opening x: denied");
        assert_eq!(serde_json::to_value(&m).unwrap(), serde_json::json!({ "key": "error.other", "detail": "opening x: denied" }));
    }

    /// Every `msg!("key", a = ..)` and `Msg::new("key")` in the Rust names a key, and fills in what it needs.
    #[test]
    fn every_message_the_rust_names_is_in_the_english() {
        let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let mut seen = 0;
        let mut dirs: Vec<std::path::PathBuf> = ["src-tauri/src", "crates"].iter().map(|d| root.join(d)).collect();
        while let Some(dir) = dirs.pop() {
            for e in std::fs::read_dir(&dir).unwrap() {
                let path = e.unwrap().path();
                if path.is_dir() {
                    dirs.push(path);
                } else if path.extension().is_some_and(|x| x == "rs") && !path.ends_with("locale.rs") {
                    let source = std::fs::read_to_string(&path).unwrap();
                    for start in ["msg!(", "Msg::new("] {
                        for call in source.split(start).skip(1) {
                            let call = call.trim_start();
                            let Some(key) = call.strip_prefix('"').and_then(|c| c.split('"').next()) else { continue };
                            seen += 1;
                            assert!(locales().texts["en"].contains_key(key), "{} names the message {key}, which locales/en.json has not", path.display());
                        }
                    }
                }
            }
        }
        assert!(seen > 0);
    }
}
