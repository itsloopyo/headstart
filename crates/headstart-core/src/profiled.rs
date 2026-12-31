// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Whether one of a backend's profiles names the running game, read the way the backend
//! itself picks its profile, so Headstart knows before loading anything whether the game has
//! been tuned or would run on the engine's defaults.

use std::path::{Path, PathBuf};

use serde::Serialize;

use crate::catalog::{CatalogGame, OnlineWarning};
use crate::engine::Probe;
use crate::locale::{Arg, Msg};
use crate::manifest::{find_path, glob, split_files_path, Entry};
use crate::{msg, Error};

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "kebab-case")]
pub enum Profiled {
    /// A profile names this game; `path` is its file. `refused_anticheat` is the
    /// anti-cheat its `[game] anticheat` names that Headstart never loads into.
    Named {
        game: String,
        #[serde(skip)]
        path: PathBuf,
        #[serde(skip)]
        refused_anticheat: Option<&'static str>,
        /// "PunkBuster" when its `[game] anticheat` names it: Headstart loads into the game
        /// only by hand, once the player accepts a warning (`catalog::manual_anticheat`).
        manual_anticheat: Option<&'static str>,
        /// The profile names how the game starts without that anti-cheat
        /// (`[game.no_anticheat]`): Headstart loads into it only when it started the game
        /// that way itself and finds no anti-cheat running (`guard`).
        #[serde(skip)]
        starts_without_anticheat: bool,
        /// The player sits for the whole of the game (`[game] seated`).
        #[serde(skip)]
        seated: bool,
        /// What is still wrong with a pre-release profile (`[game] prerelease`).
        prerelease: Option<String>,
        /// What the player is told about playing online (`[game] online_warning`, `online_mode`):
        /// the player is asked first, once per process of it.
        #[serde(skip)]
        online_warning: Option<OnlineWarning>,
    },
    /// No profile names it: the backend would run on its engine's defaults.
    Untested,
    /// What picks the profile cannot be read yet (a Source mod before its client.dll
    /// loads); `reason` says what is missing.
    Pending { reason: Msg },
}

/// Why Headstart will not load into a game whose profile names `ac` in `[game] anticheat`,
/// on its own or by hand.
pub fn refused_by_profile(ac: &str) -> Msg {
    msg!("guard.refused_by_profile", anticheat = ac)
}

/// What Auto head tracking says of a game whose profile names `ac` (PunkBuster) in `[game] anticheat`:
/// it never loads into it; the player turns it on by hand or with Play, after the warning.
pub fn manual_by_profile(ac: &str) -> Msg {
    msg!("auto.manual", anticheat = ac)
}

/// The warning the player accepts before Headstart loads into a game with `ac`, one line each.
pub fn manual_warning(ac: &str) -> [String; 3] {
    [
        format!("{ac} may detect HeadStart."),
        "Once on, HeadStart stays loaded in the game until the game closes, even with tracking off.".into(),
        "Do not join an online server until you close the game.".into(),
    ]
}

/// Refuses a load by hand into a game whose profile names PunkBuster unless the player
/// accepted the warning for this load. Nothing remembers a yes: the app asks every time,
/// and the command line takes it only with the load (`--accept-warning`).
pub fn manual_consent(profile: &Profiled, accepted: bool) -> Result<(), Msg> {
    match profile {
        Profiled::Named { manual_anticheat: Some(ac), .. } if !accepted => Err(msg!("guard.accept_warning", anticheat = *ac)),
        _ => Ok(()),
    }
}

/// The warning Headstart shows before it first loads into a process of `game`, whose profile
/// has `[game] online_warning` or `online_mode`, a paragraph each; `ok` and `cancel` are the words on its buttons.
/// OK loads; Cancel leaves that process alone.
pub fn online_warning(game: &str, warning: &OnlineWarning, ok: &str, cancel: &str) -> [Msg; 3] {
    let to_cancel = match warning {
        OnlineWarning::MayBan { .. } => msg!("online.to_cancel", cancel = cancel),
        OnlineWarning::LeaveOff { mode } => msg!("online.mode_to_cancel", mode = mode, cancel = cancel),
    };
    [online_risk(game, warning), to_cancel, msg!("online.to_accept", ok = ok)]
}

/// What the online warning opens with: the risk of a ban and the profile's own advice after it,
/// or the mode to leave head tracking off for.
pub fn online_risk(game: &str, warning: &OnlineWarning) -> Msg {
    match warning {
        OnlineWarning::MayBan { advice: Some(advice), .. } => msg!("online.risk_advised", game = game, advice = online_advice(advice)),
        OnlineWarning::MayBan { advice: None, .. } => msg!("online.risk", game = game),
        OnlineWarning::LeaveOff { mode } => msg!("online.mode", mode = mode),
    }
}

/// A profile's `[game] online_advice` in the player's language. A profile this Headstart was not
/// built with (a downloaded one, a pre-release one) may have advice of its own, shown as it is.
fn online_advice(advice: &str) -> Arg {
    match advice {
        "Never play Ranked, not even in a private match." => msg!("online.advice.never_ranked").into(),
        other => other.into(),
    }
}

/// What Headstart says of a process of `game` whose player clicked Cancel on the online warning.
pub fn online_declined(game: &str) -> Msg {
    msg!("online.declined", game = game, cancel = msg!("online.button.cancel"))
}

/// Why Headstart leaves a game alone that has no working profile: a release build parks a
/// pre-release game (`[game] prerelease`) until its profile is fixed, and a game no profile
/// names until it gets one, so neither is turned on. With `shown` (a development build) both
/// are loaded as any other game, which is how a profile is made.
pub fn parked(profile: &Profiled, shown: bool) -> Option<Msg> {
    if shown {
        return None;
    }
    match profile {
        Profiled::Named { prerelease: Some(why), .. } => Some(parked_note(why)),
        Profiled::Untested => Some(unprofiled()),
        _ => None,
    }
}

/// What Headstart says of a game no profile names, in a release build.
pub fn unprofiled() -> Msg {
    msg!("auto.unprofiled")
}

/// What Headstart says of a pre-release game it parks, `why` being its `[game] prerelease`.
pub fn parked_note(why: &str) -> Msg {
    msg!("auto.prerelease", why = why)
}

impl Profiled {
    /// The player sits for the whole of the game (`[game] seated`).
    pub fn seated(&self) -> bool {
        matches!(self, Profiled::Named { seated: true, .. })
    }

    fn named(p: &CatalogGame) -> Self {
        Profiled::Named {
            game: p.name.clone(),
            path: p.path.clone(),
            refused_anticheat: p.refused_anticheat,
            manual_anticheat: p.manual_anticheat,
            starts_without_anticheat: p.no_anticheat.is_some(),
            seated: p.seated,
            prerelease: p.prerelease.clone(),
            online_warning: p.online_warning.clone(),
        }
    }
}

/// What can only be read from the running process, asked for only when a backend's
/// profiles pick their game by it.
pub trait ProcessFacts {
    fn arguments(&self) -> Result<Vec<String>, Error>;
    /// The full path of a loaded module, by file name.
    fn module_path(&self, name: &str) -> Result<Option<PathBuf>, Error>;
}

/// The Source mod a game runs, as the Source backend reads it: client.dll loads from
/// `<game>\<mod>\bin`, in Garry's Mod's 64-bit build from `<game>\garrysmod\bin\win64`, and in
/// Vampire: The Masquerade - Bloodlines from `<game>\Vampire\cl_dlls`.
fn source_mod(process: &dyn ProcessFacts) -> Result<Result<String, Msg>, Error> {
    let Some(client) = process.module_path("client.dll")? else {
        return Ok(Err(msg!("auto.pending_source")));
    };
    let named = |p: &Path, name: &str| p.file_name().is_some_and(|n| n.eq_ignore_ascii_case(name));
    let cl_dlls = client.parent().filter(|f| named(f, "cl_dlls"));
    let folder = client.parent().map(|f| if named(f, "win64") { f.parent() } else { Some(f) });
    let bin = cl_dlls.or(folder.flatten().filter(|b| named(b, "bin")));
    match bin.and_then(Path::parent).and_then(Path::file_name) {
        Some(m) => Ok(Ok(m.to_string_lossy().into_owned())),
        None => Err(Error::Invalid(format!(
            "client.dll is at {}, not in a <mod>\\bin, <mod>\\bin\\win64 or <mod>\\cl_dlls folder",
            client.display()
        ))),
    }
}

/// The profile of `profiles` that names the game in `probe`, picked the way its backend
/// picks it. A Source profile is picked by the mod client.dll loads from (the profile named
/// for the mod first, else the one whose `[game] mod` or `also_mod` names it with its `files`
/// and `product` holding) and a Java one by the main class. Any other is picked by the executable: the profile named for it first,
/// else the one whose `[game] exe` or `also_exe` names it with its `files` beside it and
/// its `product` matching. Two profiles that both name the game are an error, as they are
/// to the backend.
pub fn find(
    profiles: &[CatalogGame],
    probe: &Probe,
    list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>,
    process: &dyn ProcessFacts,
) -> Result<Profiled, Error> {
    if let Some(found) = find_by_mod(profiles, probe, list, process)? {
        return Ok(found);
    }
    if let Some(found) = find_by_main(profiles, process)? {
        return Ok(found);
    }
    find_by_exe(profiles, probe, list)
}

/// A Source profile for the mod the game runs, or `Pending` until its client.dll says which.
/// `None` when no profile picks its game by a mod, or none of those names this one.
fn find_by_mod(
    profiles: &[CatalogGame],
    probe: &Probe,
    list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>,
    process: &dyn ProcessFacts,
) -> Result<Option<Profiled>, Error> {
    let by_mod: Vec<&CatalogGame> = profiles.iter().filter(|p| !p.mods.is_empty()).collect();
    if by_mod.is_empty() {
        return Ok(None);
    }
    let m = match source_mod(process)? {
        Ok(m) => m,
        Err(reason) => return Ok(Some(Profiled::Pending { reason })),
    };
    let stem_is_mod = |p: &CatalogGame| p.path.file_stem().is_some_and(|s| s.to_string_lossy().eq_ignore_ascii_case(&m));
    if let Some(p) = by_mod.iter().find(|p| stem_is_mod(p)) {
        return Ok(Some(Profiled::named(p)));
    }
    let mut named = Vec::new();
    for p in by_mod {
        if p.mods.iter().any(|n| n.eq_ignore_ascii_case(&m)) && product_and_files_hold(p, probe, list)? {
            named.push(p);
        }
    }
    match named.as_slice() {
        [] => Ok(None),
        [p] => Ok(Some(Profiled::named(p))),
        [a, b, ..] => Err(Error::Invalid(format!(
            "profiles {} and {} both name the mod {m}; tell them apart with [game] files or product",
            a.path.display(),
            b.path.display()
        ))),
    }
}

/// A Java profile whose `[java] main` is what the launcher runs. `None` when no profile picks
/// its game by one, or none of those names this one.
fn find_by_main(profiles: &[CatalogGame], process: &dyn ProcessFacts) -> Result<Option<Profiled>, Error> {
    let by_main: Vec<&CatalogGame> = profiles.iter().filter(|p| !p.java_mains.is_empty()).collect();
    if by_main.is_empty() {
        return Ok(None);
    }
    let main = crate::java::program(&process.arguments()?).map_err(Error::Invalid)?;
    Ok(by_main.iter().find(|p| main.as_ref().is_some_and(|m| p.java_mains.contains(m))).map(|p| Profiled::named(p)))
}

/// The profile that names the game by its executable, among those that pick by neither a
/// mod nor a main class.
fn find_by_exe(profiles: &[CatalogGame], probe: &Probe, list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> Result<Profiled, Error> {
    let by_exe: Vec<&CatalogGame> = profiles.iter().filter(|p| p.mods.is_empty() && p.java_mains.is_empty()).collect();
    let exe_stem = Path::new(&probe.executable_name).file_stem().map(|s| s.to_string_lossy().into_owned());
    let named_for_exe = |p: &CatalogGame| match (&exe_stem, p.path.file_stem()) {
        (Some(exe), Some(stem)) => stem.to_string_lossy().eq_ignore_ascii_case(exe),
        _ => false,
    };
    if let Some(p) = by_exe.iter().find(|p| named_for_exe(p)) {
        return Ok(Profiled::named(p));
    }
    let mut named = Vec::new();
    for p in by_exe {
        if exe_profile_names(p, probe, list)? {
            named.push(p);
        }
    }
    match named.as_slice() {
        [] => Ok(Profiled::Untested),
        [p] => Ok(Profiled::named(p)),
        [a, b, ..] => Err(Error::Invalid(format!(
            "profiles {} and {} both name {}; tell them apart with [game] files or product",
            a.path.display(),
            b.path.display(),
            probe.executable_name
        ))),
    }
}

fn exe_profile_names(p: &CatalogGame, probe: &Probe, list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> Result<bool, Error> {
    if !p.exes.iter().any(|e| glob(e, &probe.executable_name)) {
        return Ok(false);
    }
    product_and_files_hold(p, probe, list)
}

/// Whether a profile's `[game] product` matches the exe's and every `[game] files` entry is
/// there beside it, as native/common's ProductAndFilesHold checks them.
fn product_and_files_hold(p: &CatalogGame, probe: &Probe, list: &dyn Fn(&Path) -> Result<Vec<Entry>, Error>) -> Result<bool, Error> {
    if let Some(product) = &p.product {
        if !probe.product_name.as_deref().is_some_and(|n| n.eq_ignore_ascii_case(product)) {
            return Ok(false);
        }
    }
    let Some(dir) = probe.executable_directory.as_deref() else { return Ok(p.files.is_empty()) };
    for f in &p.files {
        let (ups, names) = split_files_path(f).map_err(Error::Invalid)?;
        let Some(d) = Path::new(dir).ancestors().nth(ups) else { return Ok(false) };
        if find_path(d, &names, list)?.is_none() {
            return Ok(false);
        }
    }
    Ok(true)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::collections::BTreeMap;

    /// For tests whose profiles never ask the process anything.
    pub(crate) struct NoProcess;

    impl ProcessFacts for NoProcess {
        fn arguments(&self) -> Result<Vec<String>, Error> {
            panic!("the test asked for the command line")
        }
        fn module_path(&self, name: &str) -> Result<Option<PathBuf>, Error> {
            panic!("the test asked for module {name}")
        }
    }

    struct Fake {
        args: Vec<String>,
        modules: BTreeMap<String, PathBuf>,
    }

    impl ProcessFacts for Fake {
        fn arguments(&self) -> Result<Vec<String>, Error> {
            Ok(self.args.clone())
        }
        fn module_path(&self, name: &str) -> Result<Option<PathBuf>, Error> {
            Ok(self.modules.get(&name.to_ascii_lowercase()).cloned())
        }
    }

    fn game(name: &str) -> CatalogGame {
        CatalogGame { name: name.into(), ..CatalogGame::default() }
    }

    #[test]
    fn a_game_with_punkbuster_is_loaded_into_only_with_the_warning_accepted() {
        let pb = Profiled::Named {
            game: "F.E.A.R.".into(),
            path: PathBuf::new(),
            refused_anticheat: None,
            manual_anticheat: Some("PunkBuster"),
            starts_without_anticheat: false,
            seated: false,
            prerelease: None,
            online_warning: None,
        };
        assert_eq!(manual_consent(&pb, false), Err(msg!("guard.accept_warning", anticheat = "PunkBuster")));
        assert_eq!(manual_consent(&pb, true), Ok(()));
        assert_eq!(manual_consent(&named("Prey"), false), Ok(()));
        assert_eq!(manual_consent(&Profiled::Untested, false), Ok(()));
        let [first, ..] = manual_warning("PunkBuster");
        assert_eq!(first, "PunkBuster may detect HeadStart.");
    }

    #[test]
    fn a_game_whose_profile_warns_about_online_play_carries_the_warning_to_its_answer() {
        let sega = OnlineWarning::MayBan { why: "SEGA may ban".into(), advice: None };
        let p = CatalogGame { exes: vec!["s.exe".into()], online_warning: Some(sega.clone()), ..game("Sonic") };
        let Profiled::Named { online_warning, .. } = find(&[p], &probe("s.exe"), &no_files, &NoProcess).unwrap() else { panic!("named") };
        assert_eq!(online_warning.as_ref(), Some(&sega));
        let text = said(super::online_warning("Sonic", &sega, "OK", "Cancel"));
        assert!(text.starts_with("Sonic may ban players who use outside tools online. Only play offline or on private servers"), "{text}");
        assert!(text.contains("If you are going to play online, click Cancel"), "{text}");
        assert!(!text.contains('\u{2014}'), "no em-dashes");
        let advised = said(super::online_warning("G", &OnlineWarning::MayBan { why: "SEGA may ban".into(), advice: Some("Never Ranked.".into()) }, "OK", "Cancel"));
        assert!(advised.contains("private servers with head tracking. Never Ranked.\n\nIf you are going to play online"), "{advised}");
    }

    #[test]
    fn a_game_with_one_mode_to_stay_out_of_names_it_and_speaks_of_no_ban() {
        let text = said(super::online_warning("G", &OnlineWarning::LeaveOff { mode: "Versus".into() }, "OK", "Cancel"));
        assert_eq!(
            text,
            "Versus is online play against other people. Leave head tracking off for it.\n\n\
             If you are going to play Versus, click Cancel, and HeadStart leaves this run of the game alone.\n\n\
             Click OK to turn head tracking on."
        );
    }

    fn said(paragraphs: [Msg; 3]) -> String {
        paragraphs.map(|m| m.to_string()).join("\n\n")
    }

    #[test]
    fn every_profile_s_online_advice_is_said_in_every_language() {
        let mut seen = 0;
        let advices = shipped_games().filter_map(|g| match g.online_warning? {
            OnlineWarning::MayBan { advice, .. } => advice,
            OnlineWarning::LeaveOff { .. } => None,
        });
        for advice in advices {
            assert!(matches!(online_advice(&advice), Arg::Said(_)), "online_advice has no key for {advice:?}");
            assert_eq!(online_risk("G", &OnlineWarning::MayBan { why: String::new(), advice: Some(advice.clone()) }).to_string(), format!("{} {advice}", msg!("online.risk", game = "G")));
            seen += 1;
        }
        assert!(seen > 0);
    }

    fn shipped_games() -> impl Iterator<Item = CatalogGame> {
        let native = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        std::fs::read_dir(native).unwrap().map(|e| e.unwrap().path().join("profiles")).filter(|d| d.is_dir()).flat_map(|d| crate::catalog::read_profiles(&d).unwrap())
    }

    #[test]
    fn a_pre_release_or_unprofiled_game_is_parked_outside_a_development_build() {
        let pre = Profiled::Named {
            game: "G".into(),
            path: PathBuf::new(),
            refused_anticheat: None,
            manual_anticheat: None,
            starts_without_anticheat: false,
            seated: false,
            prerelease: Some("the gun swings".into()),
            online_warning: None,
        };
        assert_eq!(parked(&pre, false), Some(msg!("auto.prerelease", why = "the gun swings")));
        assert_eq!(parked(&pre, true), None);
        assert_eq!(parked(&named("G"), false), None);
        assert_eq!(parked(&Profiled::Untested, false), Some(unprofiled()));
        assert_eq!(parked(&Profiled::Untested, true), None);
        assert_eq!(parked(&Profiled::Pending { reason: "r".into() }, false), None);
        let p = CatalogGame { exes: vec!["g.exe".into()], prerelease: Some("the gun swings".into()), ..game("G") };
        assert_eq!(find(&[p], &probe("g.exe"), &no_files, &NoProcess).unwrap(), pre);
    }

    fn named(game: &str) -> Profiled {
        Profiled::Named { game: game.into(), path: PathBuf::new(), refused_anticheat: None, manual_anticheat: None, starts_without_anticheat: false, seated: false, prerelease: None, online_warning: None }
    }

    fn probe(exe: &str) -> Probe {
        Probe { executable_name: exe.into(), executable_directory: Some(r"C:\G\bin".into()), ..Probe::default() }
    }

    fn no_files(_: &Path) -> Result<Vec<Entry>, Error> {
        Ok(Vec::new())
    }

    #[test]
    fn an_exe_profile_names_its_game_and_nothing_else() {
        let profiles = [CatalogGame { exes: vec!["Abzu-*.exe".into()], ..game("ABZU") }];
        assert_eq!(
            find(&profiles, &probe("abzu-win64-shipping.exe"), &no_files, &NoProcess).unwrap(),
            named("ABZU")
        );
        assert_eq!(find(&profiles, &probe("Other-Win64-Shipping.exe"), &no_files, &NoProcess).unwrap(), Profiled::Untested);
    }

    #[test]
    fn a_profile_file_named_for_the_exe_names_its_game() {
        let profiles = [
            CatalogGame { exes: vec!["StillWakesTheDeep.exe".into()], ..game("Another") },
            CatalogGame { path: PathBuf::from("profiles/StillWakesTheDeep.toml"), exes: vec!["Other.exe".into()], ..game("Still Wakes the Deep") },
        ];
        assert_eq!(
            find(&profiles, &probe("stillwakesthedeep.exe"), &no_files, &NoProcess).unwrap(),
            Profiled::Named {
                game: "Still Wakes the Deep".into(),
                path: PathBuf::from("profiles/StillWakesTheDeep.toml"),
                refused_anticheat: None,
                manual_anticheat: None,
                starts_without_anticheat: false,
                seated: false,
                prerelease: None,
                online_warning: None,
            }
        );
    }

    #[test]
    fn a_product_name_tells_two_games_with_one_exe_apart() {
        let profiles = [
            CatalogGame { exes: vec!["KingdomCome.exe".into()], product: Some("KCD".into()), ..game("KCD") },
            CatalogGame { exes: vec!["KingdomCome.exe".into()], product: Some("KCD2".into()), ..game("KCD2") },
        ];
        let p = Probe { product_name: Some("kcd2".into()), ..probe("KingdomCome.exe") };
        assert_eq!(find(&profiles, &p, &no_files, &NoProcess).unwrap(), named("KCD2"));
        let p = Probe { product_name: Some("KCD3".into()), ..probe("KingdomCome.exe") };
        assert_eq!(find(&profiles, &p, &no_files, &NoProcess).unwrap(), Profiled::Untested);
    }

    #[test]
    fn files_beside_the_exe_tell_two_games_with_one_exe_apart() {
        let profiles = [
            CatalogGame { exes: vec!["xrEngine.exe".into()], files: vec!["fsgame_soc.ltx".into()], ..game("SoC") },
            CatalogGame { exes: vec!["xrEngine.exe".into()], files: vec!["fsgame_cop.ltx".into()], ..game("CoP") },
        ];
        let cop = |d: &Path| -> Result<Vec<Entry>, Error> {
            Ok(if d == Path::new(r"C:\G\bin") { vec![Entry { name: "fsgame_cop.ltx".into(), is_dir: false }] } else { Vec::new() })
        };
        assert_eq!(find(&profiles, &probe("xrEngine.exe"), &cop, &NoProcess).unwrap(), named("CoP"));
        assert_eq!(find(&profiles, &probe("xrEngine.exe"), &no_files, &NoProcess).unwrap(), Profiled::Untested);
    }

    #[test]
    fn two_profiles_that_both_name_the_game_are_an_error() {
        let profiles = [
            CatalogGame { path: PathBuf::from("soc.toml"), exes: vec!["xrEngine.exe".into()], ..game("SoC") },
            CatalogGame { path: PathBuf::from("cop.toml"), exes: vec!["xr*.exe".into()], ..game("CoP") },
        ];
        let e = find(&profiles, &probe("xrEngine.exe"), &no_files, &NoProcess).unwrap_err().to_string();
        assert!(e.contains("soc.toml and cop.toml both name xrEngine.exe"), "{e}");
    }

    #[cfg(windows)]
    #[test]
    fn a_source_profile_is_picked_by_the_mod_client_dll_loads_from() {
        let profiles = [CatalogGame { mods: vec!["hl2".into(), "episodic".into()], ..game("Half-Life 2") }];
        let running = |path: Option<&str>| Fake {
            args: Vec::new(),
            modules: path.map(|p| ("client.dll".to_string(), PathBuf::from(p))).into_iter().collect(),
        };
        let at = |p| find(&profiles, &probe("hl2.exe"), &no_files, &running(p)).unwrap();
        assert_eq!(at(Some(r"C:\HL2\Episodic\bin\client.dll")), named("Half-Life 2"));
        assert_eq!(at(Some(r"C:\HL2\mymod\bin\client.dll")), Profiled::Untested);
        assert!(matches!(at(None), Profiled::Pending { reason } if reason.to_string().contains("client.dll")));
        let odd = find(&profiles, &probe("hl2.exe"), &no_files, &running(Some(r"C:\client.dll"))).unwrap_err().to_string();
        assert!(odd.contains("not in a <mod>\\bin, <mod>\\bin\\win64 or <mod>\\cl_dlls folder"), "{odd}");
        let win64 = find(&profiles, &probe("hl2.exe"), &no_files, &running(Some(r"C:\HL2\Episodic\win64\client.dll"))).unwrap_err();
        assert!(win64.to_string().contains("not in a <mod>\\bin"), "{win64}");
        let cl_win64 = find(&profiles, &probe("hl2.exe"), &no_files, &running(Some(r"C:\G\Vampire\cl_dlls\win64\client.dll")));
        assert!(cl_win64.unwrap_err().to_string().contains("not in a <mod>\\bin"));
    }

    #[cfg(windows)]
    #[test]
    fn bloodlines_client_dll_in_cl_dlls_names_its_mod() {
        let profiles = [CatalogGame { mods: vec!["vampire".into()], ..game("Bloodlines") }];
        let at = |client: &str| {
            let running = Fake { args: Vec::new(), modules: [("client.dll".to_string(), PathBuf::from(client))].into_iter().collect() };
            find(&profiles, &probe("vampire.exe"), &no_files, &running)
        };
        assert_eq!(at(r"C:\VtMB\Vampire\cl_dlls\client.dll").unwrap(), named("Bloodlines"));
        assert_eq!(at(r"C:\VtMB\Vampire\CL_DLLS\client.dll").unwrap(), named("Bloodlines"));
        assert!(at(r"C:\cl_dlls\client.dll").is_err());
    }

    #[cfg(windows)]
    #[test]
    fn the_shipped_source_profiles_tell_the_games_that_run_hl2_exe_apart() {
        let shipped: Vec<CatalogGame> =
            crate::shipped::profile_dirs("source").iter().flat_map(|d| crate::catalog::read_profiles(d).unwrap()).collect();
        let prerelease: Vec<CatalogGame> = crate::shipped::prerelease_native()
            .map(|native| native.join("source").join("profiles"))
            .filter(|dir| dir.is_dir())
            .map(|dir| crate::catalog::read_profiles(&dir).unwrap())
            .unwrap_or_default();
        // Renamed, each profile is found by its [game] mod alone, not its file name.
        let renamed: Vec<CatalogGame> =
            shipped.iter().enumerate().map(|(i, p)| CatalogGame { path: PathBuf::from(format!("{i}.toml")), ..p.clone() }).collect();
        let steam = r"C:\Program Files (x86)\Steam\steamapps\common";
        for profiles in [&shipped, &renamed] {
            let at = |client: &str| {
                let running = Fake { args: Vec::new(), modules: [("client.dll".to_string(), PathBuf::from(client))].into_iter().collect() };
                match find(profiles, &probe("hl2.exe"), &no_files, &running).unwrap() {
                    Profiled::Named { game, .. } => game,
                    other => panic!("{client} is not named: {other:?}"),
                }
            };
            assert_eq!(at(&format!(r"{steam}\Half-Life 2\hl2\bin\client.dll")), "Half-Life 2");
            assert_eq!(at(&format!(r"{steam}\Portal\portal\bin\client.dll")), "Portal");
            assert_eq!(at(&format!(r"{steam}\PortalRTX\portal_rtx\bin\client.dll")), "Portal with RTX");
            // Each pre-release game's client.dll, in its own mod folder, names that game.
            for game in &prerelease {
                for m in &game.mods {
                    assert_eq!(at(&format!(r"{steam}\Game\{m}\bin\client.dll")), game.name);
                }
            }
        }
    }

    #[cfg(windows)]
    #[test]
    fn garrys_mod_64_bit_client_dll_in_bin_win64_names_its_mod() {
        let profiles = [CatalogGame { mods: vec!["garrysmod".into()], ..game("Garry's Mod") }];
        let running = Fake {
            args: Vec::new(),
            modules: [("client.dll".to_string(), PathBuf::from(r"C:\GarrysMod\garrysmod\bin\win64\client.dll"))].into_iter().collect(),
        };
        assert_eq!(find(&profiles, &probe("gmod_win64.exe"), &no_files, &running).unwrap(), named("Garry's Mod"));
    }

    #[cfg(windows)]
    #[test]
    fn two_source_profiles_for_one_mod_are_told_apart_by_product_or_the_file_name() {
        let running = Fake {
            args: Vec::new(),
            modules: [("client.dll".to_string(), PathBuf::from(r"C:\G\shared\bin\client.dll"))].into_iter().collect(),
        };
        let a = CatalogGame { path: PathBuf::from("a.toml"), mods: vec!["shared".into()], product: Some("Game A".into()), ..game("A") };
        let b = CatalogGame { path: PathBuf::from("b.toml"), mods: vec!["shared".into()], product: Some("Game B".into()), ..game("B") };
        let made = |product: &str| Probe { product_name: Some(product.into()), ..probe("game.exe") };
        let game_of = |r: Profiled| match r {
            Profiled::Named { game, .. } => game,
            other => panic!("not named: {other:?}"),
        };
        let profiles = [a.clone(), b.clone()];
        assert_eq!(game_of(find(&profiles, &made("game b"), &no_files, &running).unwrap()), "B");
        assert_eq!(find(&profiles, &made("Game C"), &no_files, &running).unwrap(), Profiled::Untested);
        let any = CatalogGame { path: PathBuf::from("c.toml"), mods: vec!["shared".into()], ..game("C") };
        let e = find(&[a.clone(), any.clone()], &made("Game A"), &no_files, &running).unwrap_err().to_string();
        assert!(e.contains("a.toml and c.toml both name the mod shared"), "{e}");
        let by_name = CatalogGame { path: PathBuf::from("shared.toml"), ..any };
        assert_eq!(game_of(find(&[a, by_name], &made("Game A"), &no_files, &running).unwrap()), "C");
    }

    #[test]
    fn a_java_profile_is_picked_by_the_main_class() {
        let profiles = [CatalogGame { java_mains: vec!["net.minecraft.client.main.Main".into()], ..game("Minecraft") }];
        let running = |args: &[&str]| Fake { args: args.iter().map(|s| s.to_string()).collect(), modules: BTreeMap::new() };
        let mc = running(&["javaw.exe", "-Xmx2G", "net.minecraft.client.main.Main", "--demo"]);
        assert_eq!(find(&profiles, &probe("javaw.exe"), &no_files, &mc).unwrap(), named("Minecraft"));
        let ide = running(&["javaw.exe", "-jar", "ide.jar"]);
        assert_eq!(find(&profiles, &probe("javaw.exe"), &no_files, &ide).unwrap(), Profiled::Untested);
    }
}
