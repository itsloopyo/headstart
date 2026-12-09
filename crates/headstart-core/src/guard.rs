// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Whether anti-cheat is running in or around a game right now, for a game whose profile
//! names Easy Anti-Cheat or BattlEye and how to start it without them
//! (`[game.no_anticheat]`). Headstart loads into such a game only when it started the game
//! itself, no anti-cheat module is loaded in it, and no anti-cheat process, driver or
//! service is running; anything it cannot read counts as anti-cheat. The backends keep
//! the same lists and watch for as long as they are loaded
//! (native/common/src/anticheat_guard.h).

use std::path::{Path, PathBuf};

use crate::engine::{ends_with_ci, starts_with_ci};
use crate::locale::Msg;
use crate::msg;

/// The anti-cheat services and drivers looked for by service name, each with the
/// anti-cheat it is. One that is not installed is fine; one installed and not stopped is
/// anti-cheat running.
pub const SERVICES: &[(&str, &str)] = &[
    ("EasyAntiCheat", "Easy Anti-Cheat"),
    ("EasyAntiCheat_EOS", "Easy Anti-Cheat"),
    ("EasyAntiCheatSys", "Easy Anti-Cheat"),
    ("EasyAntiCheat_EOSSys", "Easy Anti-Cheat"),
    ("BEService", "BattlEye"),
    ("BEDaisy", "BattlEye"),
];

/// The executables that start Headstart's loads by Play: the app and the command line.
const HEADSTART_EXES: &[&str] = &["headstart.exe", "headstart-cli.exe", "headstart", "headstart-cli"];

/// The environment variable Play sets on a game it starts without its anti-cheat, to the
/// file name of the launcher the start goes around. The backend runs in such a game only
/// with it set (native/common/src/anticheat_guard.cpp).
pub const STARTED_WITHOUT_ENV: &str = "HEADSTART_STARTED_WITHOUT_ANTICHEAT";

/// The anti-cheat a module loaded in a game is part of, by its file name.
pub(crate) fn anticheat_module(name: &str) -> Option<&'static str> {
    if starts_with_ci(name, "EasyAntiCheat") {
        return Some("Easy Anti-Cheat");
    }
    if starts_with_ci(name, "BEClient") || starts_with_ci(name, "BattlEye") {
        return Some("BattlEye");
    }
    None
}

/// The anti-cheat an executable is part of, by its file name: Easy Anti-Cheat's
/// start_protected_game.exe and EasyAntiCheat* launchers and services, BattlEye's
/// BEService and <game>_BE.exe launchers. Both what started a game and what runs beside it.
pub(crate) fn anticheat_launcher(name: &str) -> Option<&'static str> {
    if name.eq_ignore_ascii_case("start_protected_game.exe") || starts_with_ci(name, "EasyAntiCheat") {
        return Some("Easy Anti-Cheat");
    }
    if starts_with_ci(name, "BEService") || starts_with_ci(name, "BattlEye") || ends_with_ci(name, "_BE.exe") {
        return Some("BattlEye");
    }
    None
}

/// The anti-cheat a loaded kernel driver is part of, by its file name.
fn anticheat_driver(name: &str) -> Option<&'static str> {
    if starts_with_ci(name, "EasyAntiCheat") {
        return Some("Easy Anti-Cheat");
    }
    if starts_with_ci(name, "BEDaisy") || starts_with_ci(name, "BattlEye") {
        return Some("BattlEye");
    }
    None
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServiceState {
    NotInstalled,
    Stopped,
    /// Running, starting, stopping or paused: anything but stopped.
    NotStopped,
}

/// The process that started the game.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Parent {
    /// It has closed, or its process id now belongs to a process started after the game.
    Gone,
    Running { pid: u32, exe: PathBuf },
}

/// What runs on the machine around the game.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Around {
    /// The file names of every running process.
    pub processes: Vec<String>,
    /// The file names of every loaded kernel driver.
    pub drivers: Vec<String>,
    /// Each of `SERVICES` by name.
    pub services: Vec<(&'static str, ServiceState)>,
}

/// What the checks read about one game.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Facts {
    pub modules: Vec<String>,
    pub parent: Parent,
    pub around: Around,
}

/// Who must have started the game for Headstart to load into it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StartedBy {
    /// This process, by its id: the app, which holds the game's process handle from
    /// the moment it started it.
    This(u32),
    /// Any running Headstart executable (`HEADSTART_EXES`): the command line, which another
    /// headstart-cli started the game from.
    Headstart,
}

fn exe_name(exe: &Path) -> String {
    exe.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| exe.display().to_string())
}

/// What is running that rules out loading into the game: an anti-cheat module in it, or an
/// anti-cheat process, driver or service on the machine. Checked for as long as the
/// backend is loaded.
pub fn running_anticheat(modules: &[String], around: &Around) -> Option<Msg> {
    if let Some((m, ac)) = modules.iter().find_map(|m| anticheat_module(m).map(|ac| (m, ac))) {
        return Some(msg!("guard.module", anticheat = ac, file = m));
    }
    if let Some((p, ac)) = around.processes.iter().find_map(|p| anticheat_launcher(p).map(|ac| (p, ac))) {
        return Some(msg!("guard.process", anticheat = ac, file = p));
    }
    if let Some((d, ac)) = around.drivers.iter().find_map(|d| anticheat_driver(d).map(|ac| (d, ac))) {
        return Some(msg!("guard.driver", anticheat = ac, file = d));
    }
    let ac_of = |name: &str| SERVICES.iter().find(|(n, _)| *n == name).map(|(_, ac)| *ac).expect("the services read are SERVICES");
    if let Some((name, _)) = around.services.iter().find(|(_, s)| *s == ServiceState::NotStopped) {
        return Some(msg!("guard.service", anticheat = ac_of(name), service = *name));
    }
    None
}

/// Why Headstart will not load into a game whose profile names how it starts without its
/// anti-cheat, or `None` when it may: `skips` is the anti-cheat launcher that start goes
/// around (its file name).
pub fn problem(facts: &Facts, skips: &str, started_by: StartedBy) -> Option<Msg> {
    if let Some(why) = running_anticheat(&facts.modules, &facts.around) {
        return Some(why);
    }
    match &facts.parent {
        Parent::Gone => Some(msg!("guard.parent_gone")),
        Parent::Running { pid, exe } => {
            let name = exe_name(exe);
            if name.eq_ignore_ascii_case(skips) {
                return Some(msg!("guard.parent_launcher", file = name));
            }
            if let Some(ac) = anticheat_launcher(&name) {
                return Some(msg!("guard.parent_anticheat", file = name, anticheat = ac));
            }
            let ours = match started_by {
                StartedBy::This(me) => *pid == me,
                StartedBy::Headstart => HEADSTART_EXES.iter().any(|h| name.eq_ignore_ascii_case(h)),
            };
            if !ours {
                return Some(msg!("guard.parent_other", file = name));
            }
            None
        }
    }
}

#[cfg(target_os = "linux")]
mod linux;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
use linux as os;
#[cfg(windows)]
use windows as os;

pub use os::{around, facts};

/// `problem` on what is read of the game in `pid` now; anything that cannot be read is a
/// reason not to load.
pub fn check(pid: u32, skips: &str, started_by: StartedBy) -> Option<Msg> {
    match facts(pid) {
        Ok(f) => problem(&f, skips, started_by),
        Err(e) => Some(msg!("guard.unchecked_running").because(e)),
    }
}

/// What one look at a game Headstart has loaded into found.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Recheck {
    Clean,
    /// Anti-cheat is running, and why that is known.
    Found(Msg),
    /// The game could not be read, and why.
    Unread(String),
}

/// `running_anticheat` on what is read of the game in `pid` now, for a game Headstart has
/// loaded into.
pub fn check_loaded(pid: u32) -> Recheck {
    match os::loaded(pid) {
        Ok((m, a)) => running_anticheat(&m, &a).map_or(Recheck::Clean, Recheck::Found),
        Err(e) => Recheck::Unread(e.to_string()),
    }
}

/// How long a game that was checked clean may go unread before that alone stops head
/// tracking in it. Windows fails to snapshot a process's modules now and then while the game
/// loads or unloads them (ERROR_PARTIAL_COPY, Ready or Not, 2026-12-04); anti-cheat that has
/// started shows in any read that gets through.
pub const UNREAD_FOR: std::time::Duration = std::time::Duration::from_secs(10);

/// Why head tracking stops in a loaded game after `seen`, or `None`. `unread_since` is when
/// its reads began to fail, kept from one look to the next.
pub fn stop_reason(seen: Recheck, unread_since: &mut Option<std::time::Instant>, now: std::time::Instant) -> Option<Msg> {
    match seen {
        Recheck::Clean => {
            *unread_since = None;
            None
        }
        Recheck::Found(why) => Some(why),
        Recheck::Unread(e) => {
            let since = *unread_since.get_or_insert(now);
            (now.duration_since(since) >= UNREAD_FOR).then(|| msg!("guard.unread", seconds = UNREAD_FOR.as_secs().to_string()).because(e))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn clean() -> Facts {
        Facts {
            modules: vec!["ReadyOrNotSteam-Win64-Shipping.exe".into(), "EOSSDK-Win64-Shipping.dll".into(), "kernel32.dll".into()],
            parent: Parent::Running { pid: 100, exe: PathBuf::from(r"C:\Users\a\AppData\Local\Headstart\headstart.exe") },
            around: Around {
                processes: vec!["steam.exe".into(), "explorer.exe".into(), "EOSOverlayRenderer-Win64-Shipping.exe".into()],
                drivers: vec!["ntoskrnl.exe".into(), "nvlddmkm.sys".into()],
                services: SERVICES.iter().map(|(n, _)| (*n, ServiceState::Stopped)).collect(),
            },
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_game_headstart_started_with_no_anticheat_running_may_be_loaded() {
        assert_eq!(problem(&clean(), "ReadyOrNot.exe", StartedBy::This(100)), None);
        assert_eq!(problem(&clean(), "ReadyOrNot.exe", StartedBy::Headstart), None);
        let mut f = clean();
        f.around.services[1].1 = ServiceState::NotInstalled;
        f.parent = Parent::Running { pid: 7, exe: PathBuf::from(r"C:\x\HEADSTART-CLI.EXE") };
        assert_eq!(problem(&f, "ReadyOrNot.exe", StartedBy::Headstart), None);
    }

    #[test]
    fn an_anticheat_module_in_the_game_rules_it_out() {
        for (m, ac) in [("EasyAntiCheat_EOS.dll", "Easy Anti-Cheat"), ("easyanticheat_x64.dll", "Easy Anti-Cheat"), ("BEClient_x64.dll", "BattlEye")] {
            let mut f = clean();
            f.modules.push(m.into());
            let why = problem(&f, "ReadyOrNot.exe", StartedBy::This(100)).unwrap().to_string();
            assert!(why.starts_with(&format!("{ac} is loaded in the game ({m})")), "{why}");
        }
        assert_eq!(anticheat_module("EOSSDK-Win64-Shipping.dll"), None, "the EOS SDK alone is not anti-cheat");
    }

    #[test]
    fn a_running_anticheat_process_driver_or_service_rules_it_out() {
        for (i, (name, ac)) in SERVICES.iter().enumerate() {
            let mut f = clean();
            f.around.services[i].1 = ServiceState::NotStopped;
            let why = problem(&f, "ReadyOrNot.exe", StartedBy::This(100)).unwrap();
            assert!(why.to_string().starts_with(&format!("{ac}'s service {name} is running")), "{why}");
            assert_eq!(running_anticheat(&f.modules, &f.around), Some(why));
        }
        for (p, ac) in [("EasyAntiCheat_EOS.exe", "Easy Anti-Cheat"), ("start_protected_game.exe", "Easy Anti-Cheat"), ("BEService_x64.exe", "BattlEye"), ("Game_BE.exe", "BattlEye")] {
            let mut f = clean();
            f.around.processes.push(p.into());
            assert!(running_anticheat(&f.modules, &f.around).unwrap().to_string().starts_with(&format!("{ac} is running ({p})")));
        }
        for (d, ac) in [("EasyAntiCheat_EOS.sys", "Easy Anti-Cheat"), ("BEDaisy.sys", "BattlEye")] {
            let mut f = clean();
            f.around.drivers.push(d.into());
            assert!(running_anticheat(&f.modules, &f.around).unwrap().to_string().starts_with(&format!("{ac}'s driver {d} is loaded")));
        }
        assert_eq!(running_anticheat(&clean().modules, &clean().around), None);
    }

    #[cfg(windows)]
    #[test]
    fn a_game_started_any_other_way_is_ruled_out() {
        let by = |exe: &str, pid: u32| Facts { parent: Parent::Running { pid, exe: PathBuf::from(exe) }, ..clean() };
        let says = |f: Facts, started_by: StartedBy| problem(&f, "ReadyOrNot.exe", started_by).unwrap().to_string();
        assert!(says(by(r"D:\Ready Or Not\ReadyOrNot.exe", 5), StartedBy::Headstart).contains("started by ReadyOrNot.exe, its anti-cheat launcher"));
        assert!(says(by(r"D:\G\start_protected_game.exe", 5), StartedBy::Headstart).contains("which starts Easy Anti-Cheat"));
        assert!(says(by(r"D:\G\Game_BE.exe", 5), StartedBy::Headstart).contains("which starts BattlEye"));
        assert!(says(by(r"C:\Steam\steam.exe", 5), StartedBy::Headstart).contains("started by steam.exe, not by HeadStart's Play"));
        assert!(says(by(r"C:\Windows\explorer.exe", 5), StartedBy::This(100)).contains("not by HeadStart's Play"));
        // Another Headstart's game is not this app's.
        assert!(says(by(r"C:\Headstart\headstart.exe", 5), StartedBy::This(100)).contains("not by HeadStart's Play"));
        assert!(says(Facts { parent: Parent::Gone, ..clean() }, StartedBy::Headstart).contains("cannot tell what started the game"));
    }

    // The test process is a Linux program here, not one running under Wine, and Linux has no explorer.exe or services.
    #[cfg(windows)]
    #[test]
    fn reads_this_test_process() {
        let f = facts(std::process::id()).unwrap();
        assert!(f.modules.iter().any(|m| m.eq_ignore_ascii_case("kernel32.dll")));
        assert!(matches!(f.parent, Parent::Running { .. }), "cargo started the tests and is still running: {:?}", f.parent);
        assert_eq!(f.around.services.len(), SERVICES.len());
        assert!(f.around.processes.iter().any(|p| p.eq_ignore_ascii_case("explorer.exe") || p.eq_ignore_ascii_case("csrss.exe")));
        assert!(!f.around.drivers.is_empty());
        assert!(check(std::process::id(), "x.exe", StartedBy::Headstart).is_some(), "the tests are not started by HeadStart");
    }

    #[test]
    fn a_process_that_is_not_running_cannot_be_checked() {
        let why = check(0xFFFF_FFF0, "x.exe", StartedBy::Headstart).unwrap().to_string();
        assert!(why.contains("could not check the game for running anti-cheat"), "{why}");
        assert!(matches!(check_loaded(0xFFFF_FFF0), Recheck::Unread(_)));
    }

    #[test]
    fn a_loaded_game_stops_on_anticheat_at_once_and_on_unread_reads_only_once_they_last() {
        let t0 = std::time::Instant::now();
        let s = std::time::Duration::from_secs;
        let mut since = None;
        assert_eq!(stop_reason(Recheck::Unread("299".into()), &mut since, t0), None);
        assert_eq!(stop_reason(Recheck::Unread("299".into()), &mut since, t0 + s(8)), None);
        assert_eq!(stop_reason(Recheck::Clean, &mut since, t0 + s(9)), None);
        assert_eq!(since, None, "a clean read starts the count again");
        assert_eq!(stop_reason(Recheck::Unread("299".into()), &mut since, t0 + s(10)), None);
        let why = stop_reason(Recheck::Unread("299".into()), &mut since, t0 + s(20)).unwrap().to_string();
        assert!(why.contains("could not check the game for running anti-cheat for 10 s (299)"), "{why}");
        assert_eq!(stop_reason(Recheck::Found("EAC".into()), &mut None, t0), Some("EAC".into()));
    }
}
