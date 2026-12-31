// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Loading the backend into a game: `inject` into a running one, and `play`, which starts
//! a game without its anti-cheat first.

use std::path::{Path, PathBuf};
use std::time::Duration;

use headstart_core::game_files::{self, Known, Place, DATA_DIR_FILE};
use headstart_core::manifest::{Backends, Identity};
use headstart_core::package::order::{self, Order};
use headstart_core::package::store::{Installed, Line};
use headstart_core::package::Entry;
use headstart_core::prefs::game;
use headstart_core::locale::Msg;
use headstart_core::profiled::Profiled;
use headstart_core::{backend, engine, guard, inject, process, stores, Error};
use serde_json::json;

use crate::args::{option, pid, port, reject_unknown, take_flag, Failure, Usage};
use crate::packages::{catalog, store};
use crate::{absolute, backend_folder, backends};

/// Whether `dll` is in `folder` or a folder under it. Both are canonicalized first, which
/// resolves `\\?\`, 8.3 short names, junctions and `/` (links on Linux), then compared
/// case-insensitively as Windows paths are. A `folder` that does not exist holds nothing.
fn is_under(dll: &Path, folder: &Path) -> Result<bool, Error> {
    let folder = match std::fs::canonicalize(folder) {
        Ok(f) => f,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(e) => return Err(Error::Io { what: format!("resolving {}", folder.display()), source: e }),
    };
    let dll = std::fs::canonicalize(dll).map_err(|e| Error::Io { what: format!("resolving {}", dll.display()), source: e })?;
    let lower = |p: &Path| p.to_string_lossy().to_lowercase();
    let (dll, folder) = (lower(&dll), lower(&folder));
    let sep = std::path::MAIN_SEPARATOR;
    Ok(dll.starts_with(&format!("{}{sep}", folder.trim_end_matches(sep))))
}

/// For a backend DLL outside Headstart's backend folder, writes the data-dir file beside it
/// that names `data_dir`, or the DLL's own folder, making that folder first. Refuses
/// `--data-dir` for Headstart's own backends, whose games' files stay in the central folders.
/// Returns whether `dll` is one of Headstart's own.
fn place_files(dll: &Path, data_dir: Option<&str>, backend_folder: &Path) -> Result<bool, Error> {
    if is_under(dll, backend_folder)? {
        if data_dir.is_some() {
            return Err(Error::Invalid(format!(
                "{} is HeadStart's own backend; a data-dir file there would move the files of every game on that engine",
                dll.display()
            )));
        }
        return Ok(true);
    }
    let beside = dll.parent().ok_or_else(|| Error::Invalid(format!("{} has no folder", dll.display())))?;
    let folder = match data_dir {
        Some(d) => absolute(Path::new(d))?,
        None => beside.to_path_buf(),
    };
    std::fs::create_dir_all(&folder).map_err(|e| Error::Io { what: format!("making the folder {}", folder.display()), source: e })?;
    let file = beside.join(DATA_DIR_FILE);
    std::fs::write(&file, format!("{}\r\n", folder.display()))
        .map_err(|e| Error::Io { what: format!("writing {}", file.display()), source: e })?;
    Ok(false)
}

/// Why the game in `pid` may not be loaded into for anti-cheat, or `None`. A game whose
/// profile or files show Easy Anti-Cheat or BattlEye is loaded into only when its profile
/// names how it starts without it and `guard::check` finds a Headstart executable started
/// it, with no anti-cheat running.
fn anticheat_refusal(backends: &Backends, probe: &engine::Probe, profile: &Option<Profiled>, pid: u32) -> Option<Msg> {
    let refusal = refused_anticheat(probe, profile)?;
    let Some(Profiled::Named { path, starts_without_anticheat: true, .. }) = profile else { return Some(refusal) };
    if let Some(why) = engine::unchecked_for_anticheat(probe) {
        return Some(why);
    }
    let start = backends.list.iter().flat_map(|b| &b.profiles).find(|g| &g.path == path).and_then(|g| g.no_anticheat.as_ref());
    let Some(start) = start else { return Some(refusal) };
    let skips = start.skips.rsplit(['/', '\\']).next().expect("rsplit gives at least one piece");
    guard::check(pid, skips, guard::StartedBy::Headstart)
}

/// Why the game's profile (`[game] anticheat`) or its files refuse it for Easy Anti-Cheat or
/// BattlEye, or `None`, whatever start the profile names around it.
fn refused_anticheat(probe: &engine::Probe, profile: &Option<Profiled>) -> Option<Msg> {
    let by_profile = match profile {
        Some(Profiled::Named { refused_anticheat: Some(ac), .. }) => Some(headstart_core::profiled::refused_by_profile(ac)),
        _ => None,
    };
    by_profile.or_else(|| engine::anticheat_refusal(probe))
}

/// Refuses a load while what picks the game's profile cannot be read yet (a Source game before
/// its client.dll loads): until then nothing says which gates the game is held to.
fn profile_settled(profile: &Option<Profiled>) -> Result<(), Error> {
    match profile {
        Some(Profiled::Pending { reason }) => Err(Error::Invalid(format!("HeadStart cannot tell which game this is yet: {reason}"))),
        _ => Ok(()),
    }
}

const ACCEPT_WARNING: &str = "--accept-warning";
const ACCEPT_ONLINE_WARNING: &str = "--accept-online-warning";
const PRERELEASE: &str = "--prerelease";
const UNTESTED: &str = "--untested";

pub fn cmd_inject(json: bool, rest: &[String]) -> Result<(), Failure> {
    let (accepted, rest) = take_flag(rest, ACCEPT_WARNING);
    let (online, rest) = take_flag(&rest, ACCEPT_ONLINE_WARNING);
    let (prerelease, rest) = take_flag(&rest, PRERELEASE);
    let (untested, rest) = take_flag(&rest, UNTESTED);
    let pid = pid(&rest, "inject")?;
    reject_unknown(&rest, 1, &["--dll", "--data-dir", "--port", "--catalog", "--key", "--store"])?;
    inject_into(json, &rest, pid, Consents { accepted_warning: accepted, accepted_online_warning: online, prerelease, untested })
}

/// Refuses a load into a pre-release game (`prerelease`, its profile's `[game] prerelease`)
/// unless `--prerelease` asked for it.
fn prerelease_consent(prerelease: Option<&str>, allowed: bool) -> Result<(), Error> {
    match prerelease {
        Some(why) if !allowed => {
            Err(Error::Invalid(format!("{}. Pass {PRERELEASE} to load into it anyway", headstart_core::profiled::parked_note(why))))
        }
        _ => Ok(()),
    }
}

/// Refuses a load into a game no profile names unless `--untested` asked for it. A game the
/// package catalog lists is loaded with its package and never comes here.
fn untested_consent(profile: &Option<Profiled>, allowed: bool) -> Result<(), Error> {
    match profile {
        Some(Profiled::Untested) if !allowed => {
            Err(Error::Invalid(format!("{}. Pass {UNTESTED} to try it on the engine's defaults", headstart_core::profiled::unprofiled())))
        }
        _ => Ok(()),
    }
}

/// Refuses a load into a game whose profile (`manual`, its `[game] anticheat` PunkBuster)
/// asks for the warning, unless `--accept-warning` accepted it; prints the warning when it did.
fn manual_consent(manual: Option<&'static str>, accepted: bool) -> Result<(), Error> {
    let Some(ac) = manual else { return Ok(()) };
    let warning = headstart_core::profiled::manual_warning(ac);
    if !accepted {
        return Err(Error::Invalid(format!(
            "this game runs {ac}. {} Pass {ACCEPT_WARNING} to load into it anyway",
            warning.join(" ")
        )));
    }
    for line in warning {
        eprintln!("{line}");
    }
    Ok(())
}

/// Refuses a load into a game whose profile warns about online play (`[game] online_warning`, `online_mode`)
/// unless `--accept-online-warning` accepted it; prints the warning when it did. The app asks
/// in a window instead (src-tauri/src/online.rs).
fn online_consent(profile: &Option<Profiled>, accepted: bool) -> Result<(), Error> {
    let Some(Profiled::Named { game, online_warning: Some(warning), .. }) = profile else { return Ok(()) };
    let risk = headstart_core::profiled::online_risk(game, warning);
    if !accepted {
        return Err(Error::Invalid(format!("{risk} Pass {ACCEPT_ONLINE_WARNING} to load into it anyway")));
    }
    eprintln!("{risk}");
    Ok(())
}

/// What the player passed to load into a game its profile holds back: `--accept-warning`,
/// `--accept-online-warning`, `--prerelease` and `--untested`.
#[derive(Clone, Copy)]
struct Consents {
    accepted_warning: bool,
    accepted_online_warning: bool,
    prerelease: bool,
    untested: bool,
}

/// The PunkBuster warning and the pre-release note the game's profile asks consent for.
fn named_gates(profile: &Option<Profiled>) -> (Option<&'static str>, Option<&str>) {
    match profile {
        Some(Profiled::Named { manual_anticheat, prerelease, .. }) => (*manual_anticheat, prerelease.as_deref()),
        _ => (None, None),
    }
}

/// The DLL `--dll` names, made absolute.
fn given_dll(rest: &[String]) -> Result<Option<PathBuf>, Failure> {
    Ok(option(rest, "--dll")?.map(|p| absolute(Path::new(p))).transpose()?)
}

/// What a game the catalog has a package for (`entry`) is loaded with: the backend that loads
/// the package, or `--dll`'s, and the released package downloaded here.
fn package_dll(
    rest: &[String],
    backends: &Backends,
    probe: &engine::Probe,
    profile: &Option<Profiled>,
    consents: Consents,
    entry: &Entry,
) -> Result<(PathBuf, Installed), Failure> {
    // A package is never loaded where the game's profile refuses it.
    if let Some(why) = refused_anticheat(probe, profile) {
        return Err(Error::Invalid(why.to_string()).into());
    }
    let (manual, pre) = named_gates(profile);
    manual_consent(manual, consents.accepted_warning)?;
    online_consent(profile, consents.accepted_online_warning)?;
    prerelease_consent(pre, consents.prerelease)?;
    // Read before anything is written for the game, so a missing download writes nothing.
    let installed = store(rest)?.current(entry, Line::Released)?.ok_or_else(|| {
        Error::Invalid(format!("{} is not downloaded yet: run 'headstart-cli package install {}'", entry.id, entry.id))
    })?;
    let name = entry.kind.backend();
    let dll = match given_dll(rest)? {
        Some(dll) => dll,
        None => backends.list.iter().find(|b| b.name == name).and_then(|b| b.dll.clone()).ok_or_else(|| {
            Error::Invalid(format!("{} is loaded by the {name} backend, and HeadStart has no 64-bit {name} backend", entry.id))
        })?,
    };
    Ok((dll, installed))
}

/// The backend DLL a game with no package is loaded with: the one its engine and profile pick,
/// or `--dll`'s where the game's anti-cheat allows it.
fn profile_dll(rest: &[String], backends: &Backends, probe: &engine::Probe, id: Identity, consents: Consents, pid: u32) -> Result<PathBuf, Failure> {
    // A package's game is known by its executable, whatever a profile cannot tell yet.
    profile_settled(&id.info.profile)?;
    if let Some(why) = anticheat_refusal(backends, probe, &id.info.profile, pid) {
        return Err(Error::Invalid(why.to_string()).into());
    }
    let (manual, pre) = named_gates(&id.info.profile);
    manual_consent(manual, consents.accepted_warning)?;
    online_consent(&id.info.profile, consents.accepted_online_warning)?;
    prerelease_consent(pre, consents.prerelease)?;
    untested_consent(&id.info.profile, consents.untested)?;
    let ours = id.dll.clone();
    let dll = match given_dll(rest)? {
        Some(dll) => dll,
        None => id.dll.ok_or_else(|| Error::Invalid(format!("HeadStart has no backend for {}", id.info.label)))?,
    };
    // A game with anti-cheat, started without it, takes only the backend that checks for it.
    let guarded = engine::anticheat(probe).is_some() || matches!(id.info.profile, Some(Profiled::Named { refused_anticheat: Some(_), .. }));
    if guarded && ours.as_ref() != Some(&dll) {
        return Err(Error::Invalid(format!(
            "this game has anti-cheat, so it takes only {}, the backend that checks for it, not {}",
            ours.map(|d| d.display().to_string()).unwrap_or_else(|| "a backend HeadStart has".into()),
            dll.display()
        ))
        .into());
    }
    Ok(dll)
}

fn inject_into(json: bool, rest: &[String], pid: u32, consents: Consents) -> Result<(), Failure> {
    // A refused game, the profile's refusal and the anti-cheat the game's files show
    // hold for a DLL given by hand too.
    let probe = process::probe(pid)?;
    if let Some(why) = engine::refused_game(&probe) {
        return Err(Error::Invalid(why.to_string()).into());
    }
    let backends = backends()?;
    let exe = process::exe_path(pid)?;
    let packaged = match catalog(rest)? {
        Some(c) => c.for_exe(&exe)?.cloned(),
        None => None,
    };
    let id = backends.identify(&probe, &process::Live(pid))?;
    let (dll, installed) = match &packaged {
        Some(entry) => {
            let (dll, installed) = package_dll(rest, &backends, &probe, &id.info.profile, consents, entry)?;
            (dll, Some(installed))
        }
        None => (profile_dll(rest, &backends, &probe, id, consents, pid)?, None),
    };
    let port = port(rest)?;
    inject::check(pid, &dll)?;
    let own = place_files(&dll, option(rest, "--data-dir")?, &backend_folder()?)?;
    let place = Place::for_dll(&dll, Known::for_game(pid)?)?;
    // A backend that can't open its log would leave the game showing as loading.
    game_files::make_folders(&place)?;
    // Only Headstart's own backends kept their games' settings beside them in earlier builds.
    let ini = if own { game_files::take_old_settings(&place, &dll, &exe)? } else { place.settings(&exe)? };
    if let Some(p) = port {
        game::set_udp_port(&ini, p)?;
    }
    let order = match &installed {
        // The agent listens where --port says, else where an OpenTrack tracker sends by default.
        Some(installed) => Some(Order::for_package(
            &place,
            &exe,
            process::started(pid)?,
            installed,
            port.unwrap_or(headstart_core::opentrack::DEFAULT_PORT),
        )?),
        None => None,
    };
    // Written with no package too: an order an earlier process with this id left would be read as this one's.
    order::prepare(&place, pid, order.as_ref())?;
    if let Err(e) = inject::inject(pid, &dll) {
        // A load that timed out may still finish, and the backend it starts reads the order.
        if matches!(e, Error::LoadTimedOut { .. }) {
            return Err(e.into());
        }
        // Left behind, the order would wait for a backend that never came.
        if let Err(gone) = order::prepare(&place, pid, None) {
            return Err(Error::Invalid(format!("{e}; and its order was not deleted: {gone}")).into());
        }
        return Err(e.into());
    }
    let log = backend::log_path_in(&place, &exe, pid)?;
    if json {
        let package = order.as_ref().map(|o| json!({ "id": o.id, "version": o.version, "folder": o.package }));
        println!("{}", serde_json::to_string(&json!({ "pid": pid, "dll": dll, "ini": ini, "port": port, "log": log, "package": package })).unwrap());
    } else {
        println!("Loaded {} into process {pid}.", dll.display());
        if let Some(o) = &order {
            println!("It loads {} {} from {}.", o.id, o.version, o.package.display());
        }
        match port {
            Some(port) => println!("Tracker port {port}, set in {}.", ini.display()),
            None => println!("Its settings are in {}.", ini.display()),
        }
        println!("The backend logs to {}", log.display());
    }
    Ok(())
}

/// How long `play` waits for the game's window before giving up on it.
const PLAY_WINDOW_WAIT: Duration = Duration::from_secs(300);
const PLAY_WINDOW_POLL: Duration = Duration::from_millis(500);

/// Waits until the game `play` started (`child`, named `name`) has a window, failing when it
/// closes first or none comes up in `PLAY_WINDOW_WAIT`.
fn wait_for_window(child: &mut std::process::Child, name: &str) -> Result<(), Error> {
    let pid = child.id();
    let deadline = std::time::Instant::now() + PLAY_WINDOW_WAIT;
    loop {
        if let Some(status) = child.try_wait().map_err(|e| Error::Io { what: format!("waiting on process {pid}"), source: e })? {
            return Err(Error::Invalid(format!("{name} closed ({status}) before its window came up")));
        }
        if process::list_windowed()?.iter().any(|w| w.pid == pid) {
            return Ok(());
        }
        if std::time::Instant::now() > deadline {
            return Err(Error::Invalid(format!("{name}'s window did not come up in {} s", PLAY_WINDOW_WAIT.as_secs())));
        }
        std::thread::sleep(PLAY_WINDOW_POLL);
    }
}

pub fn cmd_play(json: bool, rest: &[String]) -> Result<(), Failure> {
    let (online, rest) = take_flag(rest, ACCEPT_ONLINE_WARNING);
    let (prerelease, rest) = take_flag(&rest, PRERELEASE);
    let rest = &rest[..];
    let name = rest
        .first()
        .filter(|a| !a.starts_with("--"))
        .ok_or_else(|| Usage("'play' needs a game's name, as its profile's [game] name gives it".into()))?;
    reject_unknown(rest, 1, &["--dll", "--data-dir", "--port"])?;
    let backends = backends()?;
    let game = backends
        .list
        .iter()
        .flat_map(|b| &b.profiles)
        .find(|g| g.name.eq_ignore_ascii_case(name))
        .ok_or_else(|| Error::Invalid(format!("no profile is for a game named '{name}'")))?;
    prerelease_consent(game.prerelease.as_deref(), prerelease)?;
    // Asked before the game starts, so a refusal starts nothing.
    if let Some(warning) = game.online_warning.as_ref().filter(|_| !online) {
        let risk = headstart_core::profiled::online_risk(&game.name, warning);
        return Err(Error::Invalid(format!("{risk} Pass {ACCEPT_ONLINE_WARNING} to start it with head tracking")).into());
    }
    let (Some(start), Some(anticheat)) = (&game.no_anticheat, game.refused_anticheat) else {
        return Err(Error::Invalid(format!(
            "{}'s profile names no start without anti-cheat ([game.no_anticheat]); start it the usual way",
            game.name
        ))
        .into());
    };
    let found = stores::scan();
    let launch = found
        .find(&game.stores)
        .map_err(Error::Invalid)?
        .ok_or_else(|| Error::Invalid(format!("{} is not installed through a store HeadStart can find it in", game.name)))?;
    let direct = stores::direct_start(&launch, &game.stores, start, Some(anticheat)).map_err(Error::Invalid)?;
    // A package is never loaded into a game whose profile names an anti-cheat, so the game is
    // not started to find that out.
    if let Some(c) = catalog(rest)? {
        if c.for_exe(&direct.exe)?.is_some() {
            return Err(Error::Invalid(format!(
                "the catalog HeadStart keeps lists a package for {}, and a package is not loaded into a game with {anticheat}, so it was not started",
                game.name
            ))
            .into());
        }
    }
    if let Some(why) = guard::running_anticheat(&[], &guard::around()?) {
        return Err(Error::Invalid(format!("{why}. HeadStart starts the game without {anticheat} only when none is running")).into());
    }
    let mut child = stores::start_direct(&direct)?;
    let pid = child.id();
    if json {
        println!("{}", json!({ "pid": pid, "exe": direct.exe }));
    } else {
        println!("Started {} as process {pid}, without {anticheat}.", direct.exe.display());
    }
    use std::io::Write;
    std::io::stdout().flush().unwrap();
    wait_for_window(&mut child, &game.name)?;
    // Play's start goes around Easy Anti-Cheat or BattlEye; a game with PunkBuster too is
    // left to 'inject --accept-warning'.
    inject_into(json, rest, pid, Consents { accepted_warning: false, accepted_online_warning: online, prerelease, untested: false })?;
    // The backend checks what started the game as it loads, and this process is it.
    let status = child.wait().map_err(|e| Error::Io { what: format!("waiting on process {pid}"), source: e })?;
    if !json {
        println!("{} closed ({status}).", game.name);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(s: &str) -> Vec<String> {
        s.split_whitespace().map(String::from).collect()
    }

    #[test]
    fn a_game_with_punkbuster_takes_the_backend_only_with_the_warning_accepted() {
        let e = manual_consent(Some("PunkBuster"), false).unwrap_err().to_string();
        assert!(e.contains("this game runs PunkBuster. PunkBuster may detect HeadStart."), "{e}");
        assert!(e.contains("Pass --accept-warning"), "{e}");
        assert!(manual_consent(Some("PunkBuster"), true).is_ok());
        assert!(manual_consent(None, false).is_ok());
    }

    #[test]
    fn a_game_whose_profile_warns_about_online_play_takes_the_backend_only_with_the_warning_accepted() {
        let warned = Some(Profiled::Named {
            game: "Sonic Racing: CrossWorlds".into(),
            path: PathBuf::new(),
            refused_anticheat: None,
            manual_anticheat: None,
            starts_without_anticheat: false,
            seated: false,
            prerelease: None,
            online_warning: Some(headstart_core::catalog::OnlineWarning::MayBan { why: "SEGA may ban".into(), advice: None }),
        });
        let e = online_consent(&warned, false).unwrap_err().to_string();
        assert!(e.starts_with("Sonic Racing: CrossWorlds may ban players who use outside tools online."), "{e}");
        assert!(e.ends_with("Pass --accept-online-warning to load into it anyway"), "{e}");
        assert!(online_consent(&warned, true).is_ok());
        assert!(online_consent(&Some(Profiled::Untested), false).is_ok());
        assert!(online_consent(&None, false).is_ok());
    }

    #[test]
    fn a_game_whose_profile_cannot_be_picked_yet_is_not_loaded_into() {
        let pending = Some(Profiled::Pending { reason: "the Source mod is known once the game loads its client.dll".into() });
        let e = profile_settled(&pending).unwrap_err().to_string();
        assert_eq!(e, "HeadStart cannot tell which game this is yet: the Source mod is known once the game loads its client.dll");
        assert!(profile_settled(&Some(Profiled::Untested)).is_ok());
        assert!(profile_settled(&None).is_ok());
    }

    #[test]
    fn a_game_no_profile_names_takes_the_backend_only_when_asked_for() {
        let e = untested_consent(&Some(Profiled::Untested), false).unwrap_err().to_string();
        assert_eq!(e, "No profile names this game yet, so HeadStart does not turn head tracking on in it. Pass --untested to try it on the engine's defaults");
        assert!(untested_consent(&Some(Profiled::Untested), true).is_ok());
        assert!(untested_consent(&None, false).is_ok());
    }

    #[test]
    fn a_pre_release_game_takes_the_backend_only_when_asked_for() {
        let e = prerelease_consent(Some("the gun swings"), false).unwrap_err().to_string();
        assert!(e.contains("Pre-release, parked until its profile is fixed: the gun swings. Pass --prerelease"), "{e}");
        assert!(prerelease_consent(Some("the gun swings"), true).is_ok());
        assert!(prerelease_consent(None, false).is_ok());
        assert_eq!(take_flag(&args("12 --prerelease --port 5000"), "--prerelease"), (true, args("12 --port 5000")));
        assert_eq!(take_flag(&args("12"), "--prerelease"), (false, args("12")));
    }

    #[test]
    fn a_copy_outside_the_backend_folder_keeps_its_files_beside_it_or_in_data_dir() {
        let tmp = tempfile::tempdir().unwrap();
        let backend = tmp.path().join("headstart").join("backend");
        let rig = tmp.path().join("rig");
        std::fs::create_dir_all(&rig).unwrap();
        let copy = rig.join("UniversalHeadTracking.Unreal.dll");
        std::fs::write(&copy, "").unwrap();

        assert!(!place_files(&copy, None, &backend).unwrap());
        let read = game_files::read_data_dir(&std::fs::read(rig.join(DATA_DIR_FILE)).unwrap()).unwrap();
        assert_eq!(read, rig);

        let other = tmp.path().join("elsewhere");
        place_files(&copy, Some(other.to_str().unwrap()), &backend).unwrap();
        assert!(other.is_dir(), "the folder is made first");
        assert_eq!(game_files::read_data_dir(&std::fs::read(rig.join(DATA_DIR_FILE)).unwrap()).unwrap(), other);
    }

    #[test]
    fn data_dir_is_refused_for_headstart_s_own_backend() {
        let tmp = tempfile::tempdir().unwrap();
        let backend = tmp.path().join("headstart").join("backend");
        let bundled = backend.join("unreal").join("UniversalHeadTracking.Unreal.dll");
        std::fs::create_dir_all(bundled.parent().unwrap()).unwrap();
        std::fs::write(&bundled, "").unwrap();
        let e = place_files(&bundled, Some(tmp.path().to_str().unwrap()), &backend).unwrap_err().to_string();
        assert!(e.contains("is HeadStart's own backend"), "{e}");
        assert!(place_files(&bundled, None, &backend).unwrap());
        assert!(!backend.join("unreal").join(DATA_DIR_FILE).exists(), "the bundled DLL always uses the central folders");
        let neighbour = tmp.path().join("headstart").join("backend2").join("x.dll");
        std::fs::create_dir_all(neighbour.parent().unwrap()).unwrap();
        std::fs::write(&neighbour, "").unwrap();
        assert!(!is_under(&neighbour, &backend).unwrap());
    }

    // \\?\ prefixes, backslashes and case-insensitive names are Windows' spellings of a path.
    #[cfg(windows)]
    #[test]
    fn headstart_s_own_backend_is_known_by_any_spelling_of_its_path() {
        let tmp = tempfile::tempdir().unwrap();
        let backend = tmp.path().join("headstart").join("backend");
        let bundled = backend.join("unreal").join("UniversalHeadTracking.Unreal.dll");
        std::fs::create_dir_all(bundled.parent().unwrap()).unwrap();
        std::fs::write(&bundled, "").unwrap();
        let plain = std::path::absolute(&bundled).unwrap().to_string_lossy().into_owned();
        let spellings = [
            format!(r"\\?\{plain}"),
            plain.replace('\\', "/"),
            plain.to_uppercase(),
            plain.to_lowercase(),
        ];
        for dll in spellings {
            let e = place_files(Path::new(&dll), Some(tmp.path().to_str().unwrap()), &backend).unwrap_err().to_string();
            assert!(e.contains("is HeadStart's own backend"), "{dll}: {e}");
        }
        let folder = std::path::absolute(&backend).unwrap().to_string_lossy().into_owned();
        assert!(is_under(&bundled, Path::new(&format!(r"\\?\{folder}"))).unwrap());
        assert!(is_under(&bundled, Path::new(&folder.to_uppercase().replace('\\', "/"))).unwrap());
    }
}
