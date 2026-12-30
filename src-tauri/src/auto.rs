// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Auto head tracking: the game in the foreground gets head tracking without a click, and on Linux so
//! does a game whose window is not on the X display, which cannot be seen to be in front. Each
//! process is looked at once; what came of it is kept so a failure is shown, not retried.

use std::path::PathBuf;
use std::time::{Duration, Instant};

use headstart_core::engine::{self, Probe};
use headstart_core::locale::Msg;
use headstart_core::manifest::Backends;
use headstart_core::msg;
use headstart_core::package::Catalog;
use headstart_core::process::{self, WindowedProcess};
use headstart_core::profiled::{manual_by_profile, parked, refused_by_profile, ProcessFacts, Profiled};
use tauri::{AppHandle, Manager};

use crate::alert::{self, Said};
use crate::games::{backend_of, backends};
use crate::packages::Packages;
use crate::relays::{load_backend, Load};
use crate::{oldmods, plugin_games, settings, App, PRERELEASE_SHOWN};

#[derive(Debug, PartialEq, Eq)]
pub enum Decision {
    /// Load this backend DLL.
    Enable(PathBuf),
    AlreadyLoaded,
    /// Not a game Headstart supports, or not one it can tell yet: nothing to say about it,
    /// and it is looked at again later.
    Ignore,
    /// A supported game Auto head tracking will not touch, and why.
    Refuse(Msg),
    /// A supported game Auto head tracking will not touch, and why, which the player can do something
    /// about: Headstart says so in front of the game (`alert`).
    Tell(Msg, Fixable),
}

/// What the player can do about a game Auto head tracking left alone.
#[derive(Debug, PartialEq, Eq)]
pub struct Fixable {
    pub game: String,
    /// The profile's file, which tells the game from any other.
    pub profile: PathBuf,
    /// The game's key, `<backend>/<game>`, under which the player can turn the message off.
    pub key: String,
    pub fix: Fix,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Fix {
    /// Turn it on by hand, after the warning about this anti-cheat (PunkBuster).
    ByHand { anticheat: &'static str },
    /// Close it and start it with Headstart's Play, which starts it without its anti-cheat.
    Play,
    /// Set it up for HeadStart's plugin, then start it with Play.
    SetUp,
    /// Close it and start it again as Play does, with HeadStart's plugin in.
    Restart,
}

/// `started` is what `App::started_without_anticheat` says of the process: a game whose
/// files or profile show Easy Anti-Cheat or BattlEye is turned on only when its profile
/// names how it starts without it and `started` is `Some(Ok)`. A game
/// `engine::refused_game` names is refused before anything claims it. A pre-release game,
/// and a game no profile names, is refused unless `prerelease_shown` (`crate::PRERELEASE_SHOWN`).
pub fn decide(
    backends: &Backends,
    catalog: Option<&Catalog>,
    probe: &Probe,
    process: &dyn ProcessFacts,
    started: Option<Result<(), Msg>>,
    prerelease_shown: bool,
) -> Decision {
    if let Some(why) = engine::refused_game(probe) {
        return Decision::Refuse(why);
    }
    let id = match backends.identify_packaged(probe, process, catalog) {
        Ok((id, _)) => id,
        Err(e) => return Decision::Refuse(e.into()),
    };
    let Some(dll) = id.dll else { return Decision::Ignore };
    let profile = id.info.profile.expect("a claimed game has a profile answer");
    if let Some(why) = parked(&profile, prerelease_shown) {
        return Decision::Refuse(why);
    }
    let starts_without = matches!(profile, Profiled::Named { starts_without_anticheat: true, .. });
    let fixable = |fix: Fix| {
        let Profiled::Named { game, path, .. } = &profile else { unreachable!("only a game a profile names has an anti-cheat to fix") };
        Fixable { game: game.clone(), profile: path.clone(), key: format!("{}/{game}", backend_of(backends, &dll).name), fix }
    };
    let shows_anticheat = engine::anticheat(probe).is_some()
        || probe.anticheat_read_error.is_some()
        || matches!(profile, Profiled::Named { refused_anticheat: Some(_), .. });
    if shows_anticheat && starts_without {
        match started {
            Some(Ok(())) => {}
            Some(Err(why)) => return Decision::Refuse(msg!("auto.leaves_alone", why = why)),
            None => return Decision::Tell(msg!("auto.only_play"), fixable(Fix::Play)),
        }
    }
    if let Some(e) = probe.module_read_error.as_ref().or(probe.anticheat_read_error.as_ref()) {
        return Decision::Refuse(msg!("auto.unchecked").because(e));
    }
    if !(starts_without && started == Some(Ok(()))) {
        if let Some(ac) = engine::anticheat(probe) {
            return Decision::Refuse(msg!("auto.leaves_anticheat", anticheat = ac));
        }
    }
    if let Some(file) = engine::installed_mod(probe, &|n| backends.is_ours(n)) {
        return Decision::Refuse(msg!("auto.mod_installed", file = file));
    }
    if let Some(e) = &probe.mark_read_error {
        return Decision::Refuse(msg!("auto.mod_unchecked").because(e));
    }
    if backends.any_loaded(&probe.module_names) {
        return Decision::AlreadyLoaded;
    }
    match profile {
        // PunkBuster: only by hand, after the player accepts the warning (enable.rs enable_game).
        Profiled::Named { refused_anticheat: None, manual_anticheat: Some(ac), .. } => Decision::Tell(manual_by_profile(ac), fixable(Fix::ByHand { anticheat: ac })),
        Profiled::Named { refused_anticheat: Some(_), manual_anticheat: None, starts_without_anticheat: true, .. } => Decision::Enable(dll),
        Profiled::Named { refused_anticheat: Some(ac), .. } => Decision::Refuse(refused_by_profile(ac)),
        Profiled::Named { .. } => Decision::Enable(dll),
        Profiled::Untested => Decision::Refuse(msg!("auto.untested")),
        Profiled::Pending { .. } => Decision::Ignore,
    }
}

const AUTO_RECHECK: Duration = Duration::from_secs(15);

/// Lets go of games that have closed, so Auto head tracking frees the tracker's port once the
/// last one is gone. One in the headset that the list of games leaves out is looked at too.
fn forget_closed_games(app: &AppHandle) {
    let state = app.state::<App>();
    let mut pids: Vec<u32> = state.relays.lock().keys().copied().collect();
    pids.extend(state.headset.lock().windowless());
    if pids.is_empty() {
        return;
    }
    let backends = backends(app).expect("a game was turned on, so the backends loaded");
    // Only the module list is read: a whole probe reads the game's folder and executable too.
    let closed: Vec<u32> = pids
        .into_iter()
        .filter(|&pid| {
            has_closed(process::module_names(pid), &backends, || matches!(process::wait_exit(pid, Duration::ZERO), Ok(true)))
        })
        .collect();
    if closed.is_empty() {
        return;
    }
    for pid in closed {
        state.stop_game(pid);
    }
    state.reconcile();
}

/// Whether a game Headstart turned on is done with it: its backend is no longer loaded, or the
/// process has exited. A module list can fail to read while the game loads one, so a failed
/// read lets go only of a process that `exited`.
fn has_closed(modules: Result<Vec<String>, headstart_core::Error>, backends: &Backends, exited: impl FnOnce() -> bool) -> bool {
    match modules {
        Ok(m) => !backends.any_loaded(&m),
        Err(_) => exited(),
    }
}

/// `look_unseen`: whether to look at the games with no window on this display too, which reads
/// every running Wine program.
pub fn step(app: &AppHandle, own: u32, #[cfg_attr(windows, allow(unused_variables))] look_unseen: bool) {
    forget_closed_games(app);
    plugin_games::join_running(app);
    alert::forget_closed(app);
    let state = app.state::<App>();
    // An expired lease, or Headstart's window losing the focus, closes the port with no command.
    let leased = state.tracker_lease.lock().is_some();
    if leased {
        state.reconcile();
    }
    // Nothing runs while settings.toml could not be read.
    if !state.settings_with(settings::File::auto_on).unwrap_or(false) || state.tracker.lock().stopped {
        return;
    }
    // The games list shows why the backends could not be read.
    let Ok(backends) = backends(app) else { return };
    #[cfg(windows)]
    let listed = Vec::new();
    #[cfg(target_os = "linux")]
    let listed = match if look_unseen { process::list_windowed() } else { Ok(Vec::new()) } {
        Ok(listed) => listed,
        Err(e) => {
            crate::applog::line_when_changed("auto unseen", &format!("auto: the running games could not be listed, so one whose window is not on this display goes unnoticed: {e}"));
            Vec::new()
        }
    };
    for pid in to_look_at(process::foreground_pid(), own, &listed) {
        look_at(app, &backends, pid);
    }
}

/// The processes Auto head tracking looks at: the one in front, unless it is HeadStart, and each in
/// `listed` whose window is not on this display.
fn to_look_at(front: Option<u32>, own: u32, listed: &[WindowedProcess]) -> Vec<u32> {
    let unseen = listed.iter().filter(|w| w.window_unseen).map(|w| w.pid);
    front.filter(|pid| *pid != own).into_iter().chain(unseen).collect()
}

/// Turns head tracking on in `pid` if it is a game Auto head tracking may, once.
fn look_at(app: &AppHandle, backends: &Backends, pid: u32) {
    let state = app.state::<App>();
    if state.auto_done.lock().contains_key(&pid) || plugin_games::is_held(pid) {
        return;
    }
    if state.auto_ignored.lock().get(&pid).is_some_and(|at| at.elapsed() < AUTO_RECHECK) {
        return;
    }
    // A window this process may not read (one running elevated) shows its reason in
    // the game list; Auto head tracking has nothing to add.
    let Ok(probe) = process::probe(pid) else {
        state.auto_ignored.lock().insert(pid, Instant::now());
        return;
    };
    // A module list can fail to read while the game loads a module: it is read again
    // later, and the game list shows why meanwhile.
    if probe.module_read_error.is_some() {
        state.auto_ignored.lock().insert(pid, Instant::now());
        return;
    }
    let started = state.started_without_anticheat(pid);
    let catalog = app.state::<Packages>().catalog();
    let note = match decide(backends, catalog.as_deref(), &probe, &process::Live(pid), started, PRERELEASE_SHOWN) {
        Decision::Ignore => {
            state.auto_ignored.lock().insert(pid, Instant::now());
            return;
        }
        Decision::AlreadyLoaded => None,
        Decision::Refuse(why) => Some(why),
        Decision::Tell(why, fixable) => {
            tell(app, pid, fixable);
            Some(why)
        }
        Decision::Enable(dll) => match process::exe_path(pid).map(|exe| oldmods::refusal(&exe)) {
            Err(e) => Some(could_not(e.into())),
            Ok(Some(why)) => Some(msg!("auto.leaves_alone", why = why)),
            Ok(None) => match load_backend(app, &dll, pid, None) {
                Ok(Load::On(_)) => Some(msg!("auto.on")),
                // The note is on the game's page, and Auto head tracking looks again once the package is in,
                // once its download fails where a version of it is here, or once the player clicks
                // OK on the online warning.
                Ok(Load::Waiting(_)) => return,
                Err(e) => Some(could_not(e)),
            },
        },
    };
    state.auto_done.lock().insert(pid, note);
}

/// Says in front of the game in `pid` why Auto head tracking left it alone and what the player can do,
/// unless the player turned that off for the game, or started it with Play and so answered in
/// Headstart already. Once per process, as Auto head tracking looks at each once.
pub(crate) fn tell(app: &AppHandle, pid: u32, Fixable { game, profile, key, fix }: Fixable) {
    let state = app.state::<App>();
    if fix == Fix::Restart {
        // A process that cannot be read has closed.
        let Ok(age) = process::age(pid) else { return };
        if state.plays.lock().started_process(&profile, age, Instant::now()) {
            return;
        }
        // It cannot be turned off: with it off, the game would go without head tracking unsaid.
        let told = alert::tell_heard(app, &game, Said::Restart, pid, None).and_then(|heard| plugin_games::restart_on_yes(app, pid, game.clone(), key, heard));
        if let Err(e) = told {
            crate::applog::line(&format!("auto: could not offer in front of {game} (process {pid}) to restart it: {e}"));
        }
        return;
    }
    if state.plays.lock().started(&profile, Instant::now()) {
        return;
    }
    match state.settings_with(|f| f.quiet_game(&key)) {
        Ok(true) => return,
        Ok(false) => {}
        Err(e) => crate::applog::line(&format!("auto: settings.toml could not be read, so the window in front of {game} shows whether or not it was turned off: {e}")),
    }
    let said = match fix {
        Fix::ByHand { anticheat } => Said::Manual { pid, anticheat: anticheat.to_string() },
        Fix::Play => Said::OnlyPlay,
        Fix::SetUp => Said::SetUp { key: key.clone() },
        Fix::Restart => unreachable!("answered above"),
    };
    if let Err(e) = alert::tell(app, &game, said, pid, key) {
        crate::applog::line(&format!("auto: could not say in front of {game} (process {pid}) why Auto head tracking left it alone: {e}"));
    }
}

fn could_not(why: Msg) -> Msg {
    // The window puts this one right with a button, and needs no more said around it.
    if why.key == "enable.flatpak_closed" {
        return why;
    }
    why.within(msg!("auto.failed_unsaid"), |why| msg!("auto.failed", why = why))
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::catalog::CatalogGame;
    use headstart_core::manifest;
    use headstart_core::Error;
    use std::path::Path;

    #[test]
    fn a_game_goes_on_when_the_backends_in_use_no_longer_have_its_own() {
        let modules = |names: &[&str]| Ok(names.iter().map(|n| n.to_string()).collect());
        assert!(!has_closed(modules(&["game.exe", "UniversalHeadTracking.Pulled.dll"]), &backends(), || false));
        assert!(has_closed(modules(&["game.exe"]), &backends(), || false));
        let mut p = ue_game();
        p.module_names.push("UniversalHeadTracking.Pulled.dll".into());
        assert_eq!(decide(&backends(), &p), Decision::AlreadyLoaded);
    }

    #[test]
    fn looks_at_the_game_in_front_and_at_those_whose_window_is_not_on_this_display() {
        let w = |pid, window_unseen| WindowedProcess { pid, name: "Game".into(), title: "Game".into(), exe_path: None, window_unseen };
        let listed = [w(3, false), w(4, true)];
        assert_eq!(to_look_at(Some(3), 1, &listed), [3, 4]);
        assert_eq!(to_look_at(None, 1, &listed), [4], "a Wayland game in front leaves X11 with none");
        assert_eq!(to_look_at(Some(1), 1, &listed), [4]);
        assert!(to_look_at(None, 1, &listed[..1]).is_empty());
    }

    struct NoProcess;

    impl ProcessFacts for NoProcess {
        fn arguments(&self) -> Result<Vec<String>, Error> {
            panic!("the test asked for the command line")
        }
        fn module_path(&self, name: &str) -> Result<Option<PathBuf>, Error> {
            panic!("the test asked for module {name}")
        }
    }

    #[test]
    fn a_game_is_let_go_once_its_backend_is_gone_or_it_has_exited() {
        let b = backends();
        let ours = vec!["FSD-Win64-Shipping.exe".to_string(), "UniversalHeadTracking.Unreal.dll".to_string()];
        assert!(!has_closed(Ok(ours), &b, || panic!("the module list read")));
        assert!(has_closed(Ok(vec!["FSD-Win64-Shipping.exe".to_string()]), &b, || panic!("the module list read")));
        let unread = || Err(Error::Invalid("Module32NextW(42)".into()));
        assert!(!has_closed(unread(), &b, || false), "a module list that failed to read is not a closed game");
        assert!(has_closed(unread(), &b, || true));
    }

    fn backends() -> Backends {
        let text = "name = \"unreal\"\nlabel = \"Unreal\"\ndll = \"UniversalHeadTracking.Unreal.dll\"\n[[game]]\ndetector = \"unreal-engine\"\n";
        let mut b = manifest::parse("unreal", Path::new(r"C:\b\unreal\manifest.toml"), text).unwrap();
        b.profiles.push(CatalogGame { name: "Deep Rock Galactic".into(), exes: vec!["FSD-Win64-Shipping.exe".into()], ..CatalogGame::default() });
        Backends { list: vec![b] }
    }

    fn ue_game() -> Probe {
        Probe {
            executable_name: "FSD-Win64-Shipping.exe".into(),
            module_names: vec!["FSD-Win64-Shipping.exe".into(), "kernel32.dll".into()],
            ..Probe::default()
        }
    }

    fn decide(b: &Backends, p: &Probe) -> Decision {
        super::decide(b, None, p, &NoProcess, None, false)
    }

    #[test]
    fn refuses_a_game_whose_module_list_could_not_be_read() {
        let mut p = ue_game();
        p.module_read_error = Some("module list unreadable (denied)".into());
        assert_eq!(
            decide(&backends(), &p),
            Decision::Refuse(msg!("auto.unchecked").because("module list unreadable (denied)"))
        );
    }

    /// Ready or Not's shape: EAC by its profile and its EOS bootstrapper, with a start without it.
    fn eac_game() -> (Backends, Probe) {
        let mut b = backends();
        b.list[0].profiles[0].refused_anticheat = Some("Easy Anti-Cheat");
        b.list[0].profiles[0].no_anticheat = Some(headstart_core::catalog::ExeStart {
            exe: "FSD/Binaries/Win64/FSD-Win64-Shipping.exe".into(),
            args: Vec::new(),
            dir: None,
            skips: "FSD.exe".into(),
            evidence: "e".into(),
            online: Some("o".into()),
        });
        let p = Probe { eos_anticheat: Some(r"C:\g\FSD.exe".into()), ..ue_game() };
        (b, p)
    }

    #[cfg(windows)]
    #[test]
    fn turns_on_a_game_with_anticheat_only_when_play_started_it_without() {
        let (b, p) = eac_game();
        let dll = Decision::Enable(PathBuf::from(r"C:\b\unreal\UniversalHeadTracking.Unreal.dll"));
        assert_eq!(super::decide(&b, None, &p, &NoProcess, Some(Ok(())), false), dll);
        let play = Fixable { game: "Deep Rock Galactic".into(), profile: PathBuf::new(), key: "unreal/Deep Rock Galactic".into(), fix: Fix::Play };
        assert_eq!(super::decide(&b, None, &p, &NoProcess, None, false), Decision::Tell(msg!("auto.only_play"), play));
        let why = msg!("guard.parent_gone");
        assert_eq!(super::decide(&b, None, &p, &NoProcess, Some(Err(why.clone())), false), Decision::Refuse(msg!("auto.leaves_alone", why = why)));
        let mut unread = p.clone();
        unread.anticheat_read_error = Some("denied".into());
        assert!(matches!(super::decide(&b, None, &unread, &NoProcess, Some(Ok(())), false), Decision::Refuse(r) if r.to_string().contains("could not check")));
        // Without the start in its profile, Play having started it counts for nothing.
        let mut no_start = b.clone();
        no_start.list[0].profiles[0].no_anticheat = None;
        assert!(matches!(super::decide(&no_start, None, &p, &NoProcess, Some(Ok(())), false), Decision::Refuse(r) if r.to_string().contains("Easy Anti-Cheat")));
        // Nor for a game whose files show anti-cheat and whose profile names none.
        let mut plain = backends();
        plain.list[0].profiles[0].refused_anticheat = None;
        assert!(matches!(super::decide(&plain, None, &p, &NoProcess, Some(Ok(())), false), Decision::Refuse(r) if r.to_string().contains("Easy Anti-Cheat")));
    }

    #[test]
    fn leaves_a_game_with_punkbuster_to_the_player_whoever_started_it() {
        let mut b = backends();
        b.list[0].profiles[0].manual_anticheat = Some("PunkBuster");
        let fix = || Fixable { game: "Deep Rock Galactic".into(), profile: PathBuf::new(), key: "unreal/Deep Rock Galactic".into(), fix: Fix::ByHand { anticheat: "PunkBuster" } };
        let why = Decision::Tell(msg!("auto.manual", anticheat = "PunkBuster"), fix());
        assert_eq!(decide(&b, &ue_game()), why);
        // Play does not start it any differently, and its say counts for nothing here.
        assert_eq!(super::decide(&b, None, &ue_game(), &NoProcess, Some(Ok(())), false), Decision::Tell(msg!("auto.manual", anticheat = "PunkBuster"), fix()));
        let mut loaded = ue_game();
        loaded.module_names.push("UniversalHeadTracking.Unreal.dll".into());
        assert_eq!(decide(&b, &loaded), Decision::AlreadyLoaded, "turned on by hand, so Auto head tracking has nothing to say");
        // Easy Anti-Cheat or BattlEye beside it still refuses it outright, start or no start.
        let (mut eac, p) = eac_game();
        eac.list[0].profiles[0].manual_anticheat = Some("PunkBuster");
        assert!(matches!(super::decide(&eac, None, &p, &NoProcess, Some(Ok(())), false), Decision::Refuse(r) if r.to_string().contains("Easy Anti-Cheat")));
    }

    #[cfg(windows)]
    #[test]
    fn turns_on_a_pre_release_game_only_where_pre_release_games_are_shown() {
        let mut b = backends();
        b.list[0].profiles[0].prerelease = Some("the gun swings".into());
        assert_eq!(decide(&b, &ue_game()), Decision::Refuse(msg!("auto.prerelease", why = "the gun swings")));
        let dll = Decision::Enable(PathBuf::from(r"C:\b\unreal\UniversalHeadTracking.Unreal.dll"));
        assert_eq!(super::decide(&b, None, &ue_game(), &NoProcess, None, true), dll);
    }

    #[cfg(windows)]
    #[test]
    fn enables_a_supported_game() {
        assert_eq!(decide(&backends(), &ue_game()), Decision::Enable(PathBuf::from(r"C:\b\unreal\UniversalHeadTracking.Unreal.dll")));
    }

    #[test]
    fn ignores_what_it_does_not_support() {
        let p = Probe { executable_name: "notepad.exe".into(), ..Probe::default() };
        assert_eq!(decide(&backends(), &p), Decision::Ignore);
    }

    #[test]
    fn leaves_a_game_no_profile_names_parked_or_in_a_development_build_to_the_user() {
        let p = Probe { executable_name: "Abzu-Win64-Shipping.exe".into(), ..ue_game() };
        assert_eq!(decide(&backends(), &p), Decision::Refuse(msg!("auto.unprofiled")));
        let dev = |p: &Probe| super::decide(&backends(), None, p, &NoProcess, None, true);
        assert_eq!(dev(&p), Decision::Refuse(msg!("auto.untested")));
        let mut loaded = p;
        loaded.module_names.push("UniversalHeadTracking.Unreal.dll".into());
        assert_eq!(dev(&loaded), Decision::AlreadyLoaded, "turned on by hand, so Auto head tracking has nothing to say");
    }

    #[test]
    fn refuses_a_game_whose_profile_names_eac_or_battleye() {
        let mut b = backends();
        b.list[0].profiles[0].refused_anticheat = Some("BattlEye");
        assert_eq!(decide(&b, &ue_game()), Decision::Refuse(refused_by_profile("BattlEye")));
    }

    #[test]
    fn refuses_a_game_with_anticheat() {
        let mut p = ue_game();
        p.sibling_names.push("EasyAntiCheat".into());
        assert!(matches!(decide(&backends(), &p), Decision::Refuse(r) if r.to_string().contains("Easy Anti-Cheat")));
    }

    #[test]
    fn refuses_a_game_started_by_an_eos_bootstrapper_or_one_it_could_not_check() {
        let mut p = ue_game();
        p.module_names.push("EOSSDK-Win64-Shipping.dll".into());
        assert!(matches!(decide(&backends(), &p), Decision::Enable(_)), "the EOS SDK alone is not anti-cheat");
        p.eos_anticheat = Some(r"C:\g\ReadyOrNot.exe".into());
        assert!(matches!(decide(&backends(), &p), Decision::Refuse(r) if r.to_string().contains("Easy Anti-Cheat")));
        p.eos_anticheat = None;
        p.anticheat_read_error = Some("reading ReadyOrNot.ini: denied".into());
        assert!(matches!(decide(&backends(), &p), Decision::Refuse(r) if r.to_string().contains("could not check the game for anti-cheat")));
    }

    #[test]
    fn refuses_a_game_with_its_own_head_tracking_mod() {
        let mut p = ue_game();
        p.sibling_names.push("CameraUnlock.ini".into());
        assert!(matches!(decide(&backends(), &p), Decision::Enable(_)));
        p.sibling_names.push("DeepRockGalacticHeadTracking.asi".into());
        assert!(matches!(decide(&backends(), &p), Decision::Refuse(r) if r.to_string().contains("DeepRockGalacticHeadTracking.asi")));
    }

    #[test]
    fn refuses_deus_ex_invisible_war_whether_a_profile_names_it_or_no_backend_claims_it() {
        let refused = |d: Decision| matches!(d, Decision::Refuse(r) if r.to_string().contains("Deus Ex: Invisible War locks up the PC"));
        let mut named = backends();
        named.list[0].profiles[0].exes = vec!["DX2Main.exe".into()];
        let p = Probe { executable_name: "DX2Main.exe".into(), ..ue_game() };
        assert!(refused(super::decide(&named, None, &p, &NoProcess, Some(Ok(())), false)));
        let unclaimed = Probe { executable_name: "DX2Main.EXE".into(), ..Probe::default() };
        assert!(refused(decide(&backends(), &unclaimed)));
    }

    #[test]
    fn leaves_a_loaded_game_alone() {
        let mut p = ue_game();
        p.module_names.push("UniversalHeadTracking.Unreal.dll".into());
        assert_eq!(decide(&backends(), &p), Decision::AlreadyLoaded);
    }
}
