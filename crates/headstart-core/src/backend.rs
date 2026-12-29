// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A backend as seen from outside the game: where it logs and what its log says about how
//! far it got. Its options file is `prefs::game`'s.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::{Path, PathBuf};
use std::sync::LazyLock;

use serde::{Deserialize, Serialize};

use crate::game_files::{Known, Place};
use crate::Error;

/// The backend writes one log per game, named for the game's exe stem, where `game_files`
/// puts it for the DLL at `dll`. A game that starts a mission by running its exe again (Thief:
/// Deadly Shadows) can leave the first copy up holding that log; the backend in the new copy
/// then logs to the same name with its process id before `.log`, and that log, when there is
/// one, is this process's.
pub fn log_path(dll: &Path, game_exe: &Path, pid: u32) -> Result<PathBuf, Error> {
    let log = log_path_in(&Place::for_dll(dll, Known::for_game(pid)?)?, game_exe, pid)?;
    #[cfg(target_os = "linux")]
    crate::sandbox::check_log(pid, &log)?;
    Ok(log)
}

/// The same, in `place`.
pub fn log_path_in(place: &Place, game_exe: &Path, pid: u32) -> Result<PathBuf, Error> {
    let named = crate::process::file_pid(pid)?;
    let own = place.log(game_exe, Some(named))?;
    let written = match std::fs::metadata(&own).and_then(|m| m.modified()) {
        Ok(written) => written,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return place.log(game_exe, None),
        Err(e) => return Err(Error::Io { what: format!("looking for {}", own.display()), source: e }),
    };
    // A sandbox gives each run of a game the same few ids, so an earlier run's can be there.
    if named != pid && written < started_at(pid)? {
        return place.log(game_exe, None);
    }
    Ok(own)
}

/// When the process started, a second early for the clock ticks Linux counts it in.
fn started_at(pid: u32) -> Result<std::time::SystemTime, Error> {
    const UNIX_EPOCH_TICKS: u64 = 116_444_736_000_000_000;
    let ticks = crate::process::started(pid)? - UNIX_EPOCH_TICKS;
    Ok(std::time::UNIX_EPOCH + std::time::Duration::from_secs(ticks / 10_000_000 - 1))
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "kebab-case")]
pub enum Phase {
    /// The log is open and discovery has not finished.
    Discovering,
    /// Discovery finished and the backend reported itself running.
    Running,
    /// Discovery's latest attempt failed; `reason` is the backend's own words. The
    /// backend keeps trying, so this can still turn into `Running`.
    Stopped { reason: String },
    /// The backend's main thread threw.
    Fatal { reason: String },
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "kebab-case")]
pub enum View {
    /// The last frame the backend logged about had the head pose in it.
    Applied,
    /// The last logged frame kept the game's own view; `reason` says why (a menu, a
    /// cutscene, the toggle) in the backend's English, and `why` sorts it.
    Clean { reason: String, why: Why },
}

/// What a backend's reason for a clean view comes down to, which the page says in the player's
/// language.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Why {
    Dead,
    Paused,
    Menu,
    Loading,
    Cutscene,
    Dialogue,
    Multiplayer,
    NotPlaying,
    Camera,
    NoPlayer,
    Control,
    Screen,
    Photo,
    Vehicle,
    ToggledOff,
    Tracker,
    Anticheat,
    /// 3D and VR are for games on the player's own computer, and this one is on another's server.
    OthersServer,
    /// The game's HDR is on, and 3D and VR draw only without it.
    Hdr,
    /// The player is inside the game with a VR headset on, whose view no tracker moves.
    Inside,
    /// The same, where the game shows something else than the scene around the player.
    InsideFlat,
    Other,
}

/// status_reasons.toml.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Reasons {
    profiles: BTreeMap<Why, Vec<String>>,
    backends: BTreeMap<Why, Vec<String>>,
    starts: BTreeMap<Why, Vec<String>>,
}

static REASONS: LazyLock<Reasons> =
    LazyLock::new(|| toml::from_str(include_str!("status_reasons.toml")).expect("status_reasons.toml reads"));

impl Reasons {
    fn whole(&self) -> impl Iterator<Item = (&str, Why)> {
        self.profiles.iter().chain(&self.backends).flat_map(|(why, reasons)| reasons.iter().map(|r| (r.as_str(), *why)))
    }

    fn starts(&self) -> impl Iterator<Item = (&str, Why)> {
        self.starts.iter().flat_map(|(why, reasons)| reasons.iter().map(|r| (r.as_str(), *why)))
    }
}

impl Why {
    fn of(reason: &str) -> Why {
        static WHOLE: LazyLock<HashMap<&str, Why>> = LazyLock::new(|| REASONS.whole().collect());
        let bracketed = reason.rmatch_indices(" (").map(|(at, _)| &reason[..at]);
        std::iter::once(reason)
            .chain(bracketed)
            .find_map(|r| WHOLE.get(r).copied())
            .or_else(|| REASONS.starts().find(|(start, _)| reason.starts_with(start)).map(|(_, why)| why))
            .unwrap_or(Why::Other)
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Status {
    pub phase: Phase,
    /// `None` until the backend logs its first view decision.
    pub view: Option<View>,
    /// The last line of the log without its timestamp.
    pub last_line: Option<String>,
    /// What the game got of each feature, in the order the backend first logged them,
    /// from its `feature: <name> on` and `feature: <name> off: <reason>` lines.
    pub features: Vec<Feature>,
    /// The aim parts the log last said were not in place, by their feature names.
    #[serde(skip)]
    out: BTreeSet<String>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Feature {
    pub name: String,
    /// `None` when the feature is on; why not when it is off.
    pub off: Option<String>,
    /// What `off` comes down to for the player, where status_reasons.toml has it.
    pub why: Option<Why>,
    /// What the game draws with, where 3D is off because it does not go with that.
    pub renderer: Option<String>,
    /// It is off because something the profile counts on was not found or stopped working, not
    /// because the game or its profile does without it (native/common/src/aim_hold.h).
    pub failed: bool,
}

fn message(line: &str) -> &str {
    match line.strip_prefix('[').and_then(|r| r.split_once("] ")) {
        Some((_, rest)) => rest,
        None => line,
    }
}

/// The renderer in "the game draws with Vulkan, and 3D needs Direct3D 9, 11 or 12", which both Unity hosts log
/// (StereoPictures.cs, stereo_pictures.cpp).
fn unusable_renderer(why: &str) -> Option<String> {
    let (renderer, _) = why.strip_prefix("the game draws with ")?.split_once(", and 3D needs ")?;
    Some(renderer.to_string())
}

/// What follows `feature: ` in a log line: `<name> on` or `<name> off: <reason>`.
fn parse_feature(rest: &str) -> Option<Feature> {
    match rest.split_once(' ') {
        Some((name, "on")) => Some(Feature { name: name.to_string(), off: None, why: None, renderer: None, failed: false }),
        Some((name, state)) => state.strip_prefix("off: ").map(|why| Feature { name: name.to_string(), off: Some(why.to_string()), why: Some(Why::of(why)).filter(|w| *w != Why::Other), renderer: unusable_renderer(why), failed: false }),
        None => None,
    }
}

impl Default for Status {
    fn default() -> Status {
        Status { phase: Phase::Discovering, view: None, last_line: None, features: Vec::new(), out: BTreeSet::new() }
    }
}

impl Status {
    /// Takes in one line of a backend log as written by the cameraunlock file logger:
    /// `[HH:MM:SS.mmm] message`.
    fn take(&mut self, line: &str) {
        if line.trim().is_empty() {
            return;
        }
        let m = message(line);
        if let Some(reason) = m.strip_prefix("FATAL: ") {
            self.phase = Phase::Fatal { reason: reason.to_string() };
        } else if m.starts_with("backend: running") {
            self.phase = Phase::Running;
        } else if m.starts_with("discovery: stopped") || m.starts_with("discovery: Unreal Engine 3, stopped") {
            let reason = m.split_once("): ").or_else(|| m.split_once(": ").and_then(|(_, r)| r.split_once(": ")));
            self.phase = Phase::Stopped { reason: reason.map_or(m, |(_, r)| r).to_string() };
        } else if m == "view: head pose applied" {
            self.view = Some(View::Applied);
        } else if let Some(reason) = m.strip_prefix("view: clean view, ") {
            self.view = Some(View::Clean { reason: reason.to_string(), why: Why::of(reason) });
        } else if let Some((part, state)) = m.strip_prefix("aim part: ").and_then(|rest| rest.split_once(' ')) {
            // A part out for a few frames says so, and never says it is back.
            if state.starts_with("not in place (") && !state.contains("; out again on each frame it is missing") {
                self.out.insert(part.to_string());
            } else {
                self.out.remove(part);
                if let Some(f) = self.features.iter_mut().find(|f| f.name == part) {
                    f.failed = false;
                }
            }
        } else if let Some(rest) = m.strip_prefix("feature: ") {
            // A later attempt at discovery logs a feature again; its last word stands.
            if let Some(mut f) = parse_feature(rest) {
                if f.off.is_none() {
                    self.out.remove(&f.name);
                }
                f.failed = self.out.contains(&f.name);
                match self.features.iter_mut().find(|e| e.name == f.name) {
                    Some(e) => *e = f,
                    None => self.features.push(f),
                }
            }
        }
        self.last_line = Some(m.to_string());
    }

    fn take_all(&mut self, text: &[u8]) {
        for line in String::from_utf8_lossy(text).lines() {
            self.take(line);
        }
    }
}

#[cfg(test)]
fn parse_status(log: &str) -> Status {
    let mut s = Status::default();
    s.take_all(log.as_bytes());
    s
}

/// How many bytes from the start of a log are kept to tell a log written again from the
/// start (a new run of the game) from the same log grown.
const HEAD_LEN: usize = 64;

/// Reads one game's backend log a piece at a time: each read takes in only what was written
/// since the last, so a game's page polling its status does not read the whole log again.
#[derive(Default)]
pub struct StatusTail {
    log: PathBuf,
    /// Bytes of the log taken in, up to and including the last full line.
    taken: u64,
    head: Vec<u8>,
    status: Status,
}

impl StatusTail {
    /// The backend's status from its log at `log`, or `None` when it has written no log for
    /// this game (it was never loaded into it).
    pub fn read(&mut self, log: &Path) -> Result<Option<Status>, Error> {
        use std::io::{Read, Seek, SeekFrom};
        let io = |e| Error::Io { what: format!("reading {}", log.display()), source: e };
        let mut file = match std::fs::File::open(log) {
            Ok(f) => f,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                *self = StatusTail::default();
                return Ok(None);
            }
            Err(e) => return Err(io(e)),
        };
        let len = file.metadata().map_err(io)?.len();
        let same = self.log == log && len >= self.taken.max(self.head.len() as u64) && {
            let mut head = vec![0; self.head.len()];
            match file.read_exact(&mut head) {
                Ok(()) => head == self.head,
                Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => false,
                Err(e) => return Err(io(e)),
            }
        };
        if !same {
            *self = StatusTail { log: log.to_path_buf(), ..StatusTail::default() };
        }
        file.seek(SeekFrom::Start(self.taken)).map_err(io)?;
        let mut new = Vec::new();
        file.read_to_end(&mut new).map_err(io)?;
        if self.taken + (new.len() as u64) < self.head.len() as u64 {
            // Cut short since its length was read: written again from the start.
            *self = StatusTail::default();
            return self.read(log);
        }
        if self.head.len() < HEAD_LEN {
            let at = self.head.len() as u64;
            let have = (self.taken + new.len() as u64).min(HEAD_LEN as u64);
            self.head.extend_from_slice(&new[(at - self.taken) as usize..(have - self.taken) as usize]);
        }
        // A line still being written is read again in full next time.
        let full = new.iter().rposition(|&b| b == b'\n').map_or(0, |at| at + 1);
        self.status.take_all(&new[..full]);
        self.taken += full as u64;
        if full == new.len() {
            return Ok(Some(self.status.clone()));
        }
        let mut status = self.status.clone();
        status.take_all(&new[full..]);
        Ok(Some(status))
    }
}

/// The backend's status from its log, or `None` when it has written no log for this
/// game (it was never loaded into it).
pub fn read_status(log: &Path) -> Result<Option<Status>, Error> {
    StatusTail::default().read(log)
}

/// The last `count` lines of the backend's log, or `None` when it has written none.
pub fn log_tail(log: &Path, count: usize) -> Result<Option<Vec<String>>, Error> {
    match std::fs::read(log) {
        Ok(bytes) => {
            let text = String::from_utf8_lossy(&bytes);
            let lines: Vec<&str> = text.lines().collect();
            Ok(Some(lines[lines.len().saturating_sub(count)..].iter().map(|l| l.to_string()).collect()))
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(Error::Io { what: format!("reading {}", log.display()), source: e }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(windows)]
    fn central(root: &Path) -> Place {
        Place::Central(Known { roaming: root.join("Roaming"), local: root.join("Local") })
    }

    #[test]
    fn log_tail_keeps_the_last_lines_and_reads_a_missing_log_as_none() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("Game.log");
        assert_eq!(log_tail(&log, 2).unwrap(), None);
        std::fs::write(&log, "one\r\ntwo\r\nthree\r\n").unwrap();
        assert_eq!(log_tail(&log, 2).unwrap(), Some(vec!["two".to_string(), "three".to_string()]));
        assert_eq!(log_tail(&log, 10).unwrap().unwrap().len(), 3);
    }

    #[test]
    fn a_start_time_that_cannot_be_read_is_an_error() {
        let now = std::time::SystemTime::now();
        let started = started_at(std::process::id()).unwrap();
        assert!(started < now && started > now - std::time::Duration::from_secs(24 * 60 * 60));
        assert!(started_at(u32::MAX).is_err());
    }

    #[cfg(windows)]
    #[test]
    fn log_is_named_for_the_game_in_the_logs_folder() {
        let dir = tempfile::tempdir().unwrap();
        let p = log_path_in(&central(dir.path()), Path::new(r"D:\G\FSD-Win64-Shipping.exe"), 42).unwrap();
        assert_eq!(p, dir.path().join(r"Local\com.cameraunlock.desktop\logs\FSD-Win64-Shipping.log"));
    }

    #[cfg(windows)]
    #[test]
    fn a_second_copy_of_the_game_reads_the_log_named_for_its_process() {
        let dir = tempfile::tempdir().unwrap();
        let place = central(dir.path());
        let logs = dir.path().join(r"Local\com.cameraunlock.desktop\logs");
        std::fs::create_dir_all(&logs).unwrap();
        let own = logs.join("T3Main.4242.log");
        std::fs::write(logs.join("T3Main.log"), "").unwrap();
        std::fs::write(&own, "").unwrap();
        assert_eq!(log_path_in(&place, Path::new(r"D:\G\T3Main.exe"), 4242).unwrap(), own);
        assert_eq!(log_path_in(&place, Path::new(r"D:\G\T3Main.exe"), 7).unwrap(), logs.join("T3Main.log"));
    }

    #[cfg(windows)]
    #[test]
    fn a_data_dir_file_beside_the_dll_puts_the_log_in_its_folder() {
        let dir = tempfile::tempdir().unwrap();
        let rig = dir.path().join("rig");
        std::fs::write(dir.path().join(crate::game_files::DATA_DIR_FILE), rig.display().to_string()).unwrap();
        let p = log_path(&dir.path().join("UniversalHeadTracking.Unreal2.dll"), Path::new(r"D:\G\T3Main.exe"), 7).unwrap();
        assert_eq!(p, rig.join("UniversalHeadTracking.T3Main.log"));
    }

    #[test]
    fn an_empty_log_is_still_discovering() {
        assert_eq!(parse_status(""), Status::default());
    }

    #[test]
    fn reads_what_each_feature_came_to_and_keeps_the_last_word() {
        let s = parse_status(
            "[1] feature: crosshair off: no profile names the game's crosshair\n\
             [2] feature: lean-collision on\n\
             [3] feature: head off: no profile names the character's head bones\n\
             [4] feature: lean-collision off: LineTraceSingle was not found\n\
             [5] feature: garbled\n",
        );
        assert_eq!(
            s.features,
            vec![
                Feature { name: "crosshair".into(), off: Some("no profile names the game's crosshair".into()), why: None, renderer: None, failed: false },
                Feature { name: "lean-collision".into(), off: Some("LineTraceSingle was not found".into()), why: None, renderer: None, failed: false },
                Feature { name: "head".into(), off: Some("no profile names the character's head bones".into()), why: None, renderer: None, failed: false },
            ]
        );
    }

    #[test]
    fn reads_what_a_game_draws_with_where_3d_does_not_go_with_that() {
        let renderer = |line: &str| parse_status(line).features.remove(0).renderer;
        // The Unity backends put the sentence together from these two strings.
        for file in ["managed/UniversalHeadTracking.Unity/Seams/StereoPictures.cs", "native/unity-il2cpp/src/stereo_pictures.cpp"] {
            let source = std::fs::read_to_string(std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").join(file)).unwrap();
            let line = source.lines().find(|l| l.contains("the game draws with ") && l.contains('=')).unwrap_or_else(|| panic!("{file} does not say what a game draws with"));
            let parts: Vec<&str> = line.split('"').collect();
            let [_, before, _, after, _] = parts[..] else { panic!("{file} puts it together in another way: {line}") };
            for name in ["Vulkan", "OpenGLCore"] {
                assert_eq!(renderer(&format!("[1] feature: stereo off: {before}{name}{after}\n")), Some(name.into()), "{file}");
            }
        }
        let java = std::fs::read_to_string(std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/java/host/src/uht/java/Eyes.java")).unwrap();
        let said = java.split('"').find(|text| text.starts_with("the game draws with ")).expect("Eyes.java says what the game draws with");
        assert_eq!(renderer(&format!("[1] feature: stereo off: {said}\n")), Some("OpenGL".into()));
        assert_eq!(renderer("[1] feature: stereo off: this Unity does not say when a frame is drawn\n"), None);
    }

    #[test]
    fn says_that_3d_is_off_for_anothers_server_until_the_player_has_left_it() {
        let on = "[1] feature: stereo on\n";
        let off = "[2] feature: stereo off: the game is on a server that is not its own\n";
        let why = |log: &str| parse_status(log).features.remove(0).why;
        assert_eq!(why(on), None);
        assert_eq!(why(&format!("{on}{off}")), Some(Why::OthersServer));
        assert_eq!(why(&format!("{on}{off}{on}")), None);
        assert_eq!(why("[1] feature: stereo off: no code in engine.dll does that\n"), None);
        assert_eq!(why("[1] feature: stereo off: the game's picture is in HDR (format 24)\n"), Some(Why::Hdr));
        assert_eq!(why("[1] feature: stereo off: the game's HDR output is on, which 3D does not draw; turn HDR off in the game's settings and start the game again\n"), Some(Why::Hdr));
    }

    #[test]
    fn an_aim_part_that_missed_is_a_failure_until_it_is_in_place() {
        // As aim_hold.cpp writes them. A part held for a few frames, or waiting for the game, is no failure.
        let missed = "[1] aim part: aim not in place (the fire routine was not found); head tracking goes on without it\n\
                      [2] feature: aim off: the fire routine was not found\n\
                      [3] feature: head off: no profile names the head\n\
                      [4] aim part: crosshair not in place (the aim could not be traced; out again on each frame it is missing, which is not logged); head tracking goes on without it\n\
                      [4] feature: crosshair off: the aim could not be traced\n\
                      [4] aim part: weapon-view waits (the asset is not loaded); head tracking goes on without it\n\
                      [5] feature: pick on\n";
        let failed = |log: &str| parse_status(log).features.into_iter().filter(|f| f.failed).map(|f| f.name).collect::<Vec<_>>();
        assert_eq!(failed(missed), ["aim"]);
        assert!(failed(&format!("{missed}[6] aim part: aim in place\n[7] feature: aim on\n")).is_empty());
        assert!(failed(&format!("{missed}[6] aim part: aim waits (the world is not built); head tracking goes on without it\n")).is_empty());
        assert_eq!(failed(&format!("{missed}[6] feature: aim on\n[7] feature: aim off: a second reason\n")), Vec::<String>::new());
    }

    #[test]
    fn running_then_view_decisions() {
        let s = parse_status(
            "[10:00:00.000] discovery: complete in 812 ms (attempt 1; ms per stage: a=1)\n\
             [10:00:00.001] backend: running, tracking on\n\
             [10:00:01.000] view: head pose applied\n\
             [10:00:02.000] view: clean view, a menu is open\n",
        );
        assert_eq!(s.phase, Phase::Running);
        assert_eq!(s.view, Some(View::Clean { reason: "a menu is open".into(), why: Why::Menu }));
        assert_eq!(s.last_line.as_deref(), Some("view: clean view, a menu is open"));
    }

    #[test]
    fn discovery_stopped_keeps_the_backends_reason() {
        let s = parse_status(
            "[10:00:00.000] discovery: stopped at GNames after 30000 ms (ms per stage: x=1): no name table found\n",
        );
        assert_eq!(s.phase, Phase::Stopped { reason: "no name table found".into() });
        let s = parse_status("[10:00:00.000] discovery: Unreal Engine 3, stopped after 5 ms: no DeProject native\n");
        assert_eq!(s.phase, Phase::Stopped { reason: "no DeProject native".into() });
    }

    #[test]
    fn a_status_tail_reads_on_from_where_it_stopped_and_again_from_the_start_of_a_new_log() {
        use std::io::Write;
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("Game.log");
        let mut tail = StatusTail::default();
        assert_eq!(tail.read(&log).unwrap(), None);
        std::fs::write(&log, "[1] feature: head on\r\n[2] backend: run").unwrap();
        let s = tail.read(&log).unwrap().unwrap();
        assert_eq!((s.phase, s.last_line.as_deref()), (Phase::Discovering, Some("backend: run")));
        let mut f = std::fs::OpenOptions::new().append(true).open(&log).unwrap();
        f.write_all(b"ning, tracking on\r\n[3] view: head pose applied\r\n").unwrap();
        drop(f);
        let s = tail.read(&log).unwrap().unwrap();
        assert_eq!(s, parse_status(&std::fs::read_to_string(&log).unwrap()));
        assert_eq!(s.phase, Phase::Running);

        let longer = "[4] FATAL: another run that wrote more than the last one had in its log\r\n";
        std::fs::write(&log, longer).unwrap();
        assert_eq!(tail.read(&log).unwrap().unwrap(), parse_status(longer));
        std::fs::write(&log, "[5] x\n").unwrap();
        assert_eq!(tail.read(&log).unwrap().unwrap(), parse_status("[5] x\n"));
    }

    #[test]
    fn fatal_wins() {
        let s = parse_status("[1] backend: running, tracking on\n[2] FATAL: bad pointer\n");
        assert_eq!(s.phase, Phase::Fatal { reason: "bad pointer".into() });
    }

    fn repo() -> PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")
    }

    fn profile_reasons() -> std::collections::BTreeSet<String> {
        fn take(table: &toml::Table, key: &str, into: &mut std::collections::BTreeSet<String>) {
            into.extend(table.get(key).and_then(toml::Value::as_str).map(str::to_string));
        }
        let mut out = std::collections::BTreeSet::new();
        let folders = std::fs::read_dir(repo().join("native")).unwrap().map(|e| e.unwrap().path().join("profiles")).filter(|d| d.is_dir());
        for file in folders.flat_map(|d| std::fs::read_dir(d).unwrap()).map(|e| e.unwrap().path()).filter(|p| p.extension().is_some_and(|x| x == "toml")) {
            let profile: toml::Table = std::fs::read_to_string(&file).unwrap().parse().unwrap_or_else(|e| panic!("{}: {e}", file.display()));
            for gate in ["gate", "menu"].iter().filter_map(|k| profile.get(*k)?.as_array()).flatten() {
                take(gate.as_table().unwrap(), "reason", &mut out);
            }
            for value in profile.get("values").and_then(toml::Value::as_table).into_iter().flat_map(|v| v.values()).filter_map(toml::Value::as_table) {
                take(value, "why", &mut out);
            }
        }
        out
    }

    #[test]
    fn every_reason_a_profile_gives_is_sorted_and_no_other_is_listed_as_a_profile_s() {
        let listed: std::collections::BTreeSet<String> = REASONS.profiles.values().flatten().cloned().collect();
        let given = profile_reasons();
        assert!(given.len() > 100, "the profiles' reasons were not found");
        let missing: Vec<_> = given.difference(&listed).collect();
        let unused: Vec<_> = listed.difference(&given).collect();
        assert!(missing.is_empty() && unused.is_empty(), "status_reasons.toml [profiles] lacks {missing:#?} and has {unused:#?}, which no profile gives");
    }

    #[test]
    fn every_backend_reason_is_in_a_backend_and_each_reason_is_one_kind() {
        fn read(dir: &Path, into: &mut String) {
            for e in std::fs::read_dir(dir).unwrap().map(|e| e.unwrap()) {
                let path = e.path();
                if e.file_type().unwrap().is_dir() {
                    if !["build", "tests", "profiles", "obj", "bin", "third_party"].iter().any(|n| path.ends_with(n)) {
                        read(&path, into);
                    }
                } else if path.extension().is_some_and(|x| x == "cpp" || x == "h" || x == "cs") {
                    into.push_str(&String::from_utf8_lossy(&std::fs::read(&path).unwrap()));
                }
            }
        }
        let mut code = String::new();
        read(&repo().join("native"), &mut code);
        read(&repo().join("managed"), &mut code);
        let gone: Vec<&str> =
            REASONS.backends.values().chain(REASONS.starts.values()).flatten().map(String::as_str).filter(|r| !code.contains(&format!("\"{r}")) && !code.contains(&format!(", {r}"))).collect();
        assert!(gone.is_empty(), "status_reasons.toml has {gone:#?}, which no backend logs");
        let mut kinds: BTreeMap<&str, Why> = BTreeMap::new();
        for (reason, why) in REASONS.whole() {
            assert_eq!(*kinds.entry(reason).or_insert(why), why, "{reason}");
        }
    }

    #[test]
    fn a_reason_with_more_after_it_is_sorted_as_the_reason_alone() {
        assert_eq!(Why::of("dead"), Why::Dead);
        assert_eq!(Why::of("the player's head is in the game itself"), Why::Inside);
        assert_eq!(Why::of("the picture in the VR headset is flat"), Why::InsideFlat);
        assert_eq!(Why::of("dead (Health gave no number)"), Why::Dead);
        assert_eq!(Why::of("on a multiplayer server (engine.max_clients (an int) 4)"), Why::Multiplayer);
        assert_eq!(Why::of("the tracker has sent nothing for 500 ms (DataFreshnessMs)"), Why::Tracker);
        assert_eq!(Why::of("a level is loading (sp_sewers1)"), Why::Loading);
        assert_eq!(Why::of("the multiplayer level mp_lobby loaded, so the pose stays off until the game restarts"), Why::Multiplayer);
        assert_eq!(Why::of("dead tired"), Why::Other);
    }
}
