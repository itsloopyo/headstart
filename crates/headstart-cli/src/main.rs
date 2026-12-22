// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! headstart-cli: Headstart for launchers and scripts. Every command takes `--json`, which
//! prints one JSON document on stdout (or, for `track`, one per line) and, on failure,
//! `{"error":{"kind":..,"message":..}}` with a non-zero exit code.

mod args;
mod load;
mod packages;

use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::Duration;

use headstart_core::backend::{self, Status};
use headstart_core::content;
use headstart_core::engine::{self, EngineMatch};
use headstart_core::game_files::Known;
use headstart_core::manifest::{Backends, EngineInfo};
use headstart_core::package::Catalog;
use headstart_core::opentrack::{self, Receiver};
use headstart_core::profiled::Profiled;
use headstart_core::survey::{self, Surveyed, Verdict};
use headstart_core::{inject, process, Error};
#[cfg(windows)]
use headstart_core::{catalog, scs, stores};
use serde::Serialize;
use serde_json::json;

use args::{option, parse_args, pid, port, reject_unknown, Args, Failure};
#[cfg(windows)]
use args::take_flag;

const HELP: &str = "\
HeadStart command line

Usage: headstart-cli [--json] <command> [options]

Commands:
  list                       Windowed processes and the engine each runs on
  scan <pid>                 One process's engine, with the evidence for it
  inject <pid> [--dll <path>] [--data-dir <folder>] [--port <n>] [--accept-warning] [--accept-online-warning] [--prerelease] [--untested]
                             Load the head-tracking backend into a running game. A game
                             whose profile names punkbuster in [game] anticheat is loaded
                             into only with --accept-warning, which accepts the warning it
                             prints for this load. A game whose profile says it may ban
                             players online ([game] online_warning) is loaded into only with
                             --accept-online-warning: play it offline or on private servers
                             only. So is one whose profile names an online mode to leave head
                             tracking off for ([game] online_mode). A pre-release game (its profile says what
                             is still wrong in [game] prerelease) is loaded into only with
                             --prerelease. A game no profile names is loaded into only with
                             --untested, which tries it on the engine's defaults. Refused
                             when the game's profile names eac or battleye in [game] anticheat,
                             or its files show Easy Anti-Cheat or BattlEye, unless the profile
                             names how the game starts without it, HeadStart (the app or
                             'headstart-cli play') started it that way and no anti-cheat runs.
                             A game's settings and log are in HeadStart's app data folders. A
                             --dll copied out of HeadStart's install keeps them beside the copy,
                             or in --data-dir, through a UniversalHeadTracking.data-dir file
                             written beside it. --port writes the tracker port into the game's
                             settings first; a game the catalog has a package for is given it
                             as the package's {port}, 4242 without --port
  flatpak-allow <pid>        On Linux: let the Flatpak app a game runs in, such as Steam, see
                             HeadStart's settings and backends, which its sandbox hides.
                             inject says when a game needs it. It holds from the app's next start
  play <game> [--dll <path>] [--data-dir <folder>] [--port <n>] [--accept-online-warning] [--prerelease]
                             Start a game whose profile names how it starts without its
                             anti-cheat ([game.no_anticheat]) that way, load the backend once
                             its window is up, and wait for it to close. <game> is the
                             profile's [game] name. Prints the game's process id first. A
                             pre-release game needs --prerelease, a game whose profile
                             warns about online play needs --accept-online-warning, and
                             --dll, --data-dir and --port are as for inject. Refused before the game starts when the
                             catalog HeadStart kept lists it: a package is never loaded into a
                             game whose profile names eac or battleye
  catalog update             Download the catalog from the catalog repo, check its signature
                             and that it is no older than the one HeadStart kept, and keep it
  package install <id> [--channel stable|dev] [--mirror <folder>]
                             Download a package the catalog lists into HeadStart's store and
                             make it the version loaded next. --mirror reads every file whose
                             name is in <folder> from there instead of the web, for trying a
                             package before its release; each is still held to its hash
  package rollback <id>      Go back to the version loaded before the current one
                             inject and package take --catalog <folder> [--key <hex>], a
                             folder holding a catalog.signed to use instead of the one HeadStart kept,
                             and --store <folder>, a store to use instead of HeadStart's
  oldmods <pid>              Whether one of our old head-tracking mods is installed beside a running
                             game: the check HeadStart makes before it turns one on
  centre <pid>               Centre a windowed game's window on its monitor as HeadStart does once it
                             turns a game on (never fullscreen, maximized or resized)
  status <pid> [--dll <path>] Whether the backend is loaded in a game and what its log says,
                             from the backend DLL the game loaded
  survey                     Every game Steam has installed: the backend that would claim it
                             and whether a profile names it, read from its files
  track [--port <n>]         Print the tracker's pose as it arrives, unsmoothed (default port 4242)
  version                    Print the version
  help                       Show this help

Exit codes: 0 done, 1 failed, 2 bad arguments.";

/// The folder headstart-cli loads its backends from: `backend\` beside this executable, or on
/// Linux, where a package has it in lib/Headstart/bin, beside that folder.
fn backend_folder() -> Result<PathBuf, Error> {
    let exe = std::env::current_exe().map_err(|e| Error::Io { what: "locating headstart-cli".into(), source: e })?;
    let dir = exe.parent().expect("an executable has a folder");
    let beside = dir.join("backend");
    if cfg!(target_os = "linux") && !beside.is_dir() && dir.file_name().is_some_and(|n| n == "bin") {
        return Ok(dir.with_file_name("backend"));
    }
    Ok(beside)
}

/// Takes Headstart's plugin out of every installed game that loads it itself. A game that is
/// running keeps the file, moved to where nothing loads it again.
#[cfg(windows)]
fn remove_plugins() -> Result<(), Failure> {
    let failed = |e: String| Failure::Core(Error::Invalid(e));
    let backends = backends()?;
    let Some(dll) = backends.list.iter().find(|b| b.name == scs::BACKEND).and_then(|b| b.dll.clone()) else { return Ok(()) };
    let documents = dirs::document_dir().ok_or_else(|| failed("Windows gave no Documents folder".into()))?;
    let installs = stores::scan();
    let running = scs::running()?;
    let mut kept = Vec::new();
    for game in catalog::catalog(&backends).into_iter().filter(|b| b.name == scs::BACKEND).flat_map(|b| b.games) {
        let Some(takes) = game.exes.iter().find_map(|e| scs::game_of(e)) else { continue };
        let out = || -> Result<(), String> {
            let Some(root) = installs.find(&game.stores)?.and_then(|l| l.root) else { return Ok(()) };
            let place = scs::Place::new(&root, takes, &documents, scs::Build::Windows);
            let out = place.withdraw(&dll, running.iter().any(|(_, g)| *g == takes)).map_err(|e| e.to_string());
            if place.is_in(&dll).map_err(|e| e.to_string())? {
                // The uninstaller reads this line, and tells the player.
                println!("kept {}", place.plugin(&dll).display());
            }
            out
        };
        // The other game's plugin comes out all the same.
        if let Err(e) = out() {
            kept.push(format!("{}: {e}", game.name));
        }
    }
    if kept.is_empty() {
        Ok(())
    } else {
        Err(failed(kept.join("; ")))
    }
}

/// The backends Headstart uses: the content it downloaded for the copy this executable is in, or
/// the ones in `backend\` beside this executable.
fn backends() -> Result<Backends, Error> {
    let installed = backend_folder()?;
    let set = content::active(&Known::from_os()?.content(), env!("CARGO_PKG_VERSION"), &installed)?;
    Backends::load(&set.map_or(installed, |s| s.backend()))
}

fn absolute(path: &Path) -> Result<PathBuf, Error> {
    std::path::absolute(path).map_err(|e| Error::Io { what: format!("resolving {}", path.display()), source: e })
}

/// The DLL of the backend that claims the game in `pid`, or loads its package.
fn bundled_dll(pid: u32) -> Result<PathBuf, Failure> {
    let catalog = packages::catalog(&[])?;
    let (id, _) = backends()?.identify_packaged(&process::probe(pid)?, &process::Live(pid), catalog.as_ref())?;
    Ok(id.dll.ok_or_else(|| Error::Invalid(format!("HeadStart has no backend for {}", id.info.label)))?)
}

#[derive(Serialize)]
struct Identified {
    #[serde(flatten)]
    process: process::WindowedProcess,
    engine: Option<EngineMatch>,
    info: Option<EngineInfo>,
    /// Why the process could not be probed, when it could not.
    probe_error: Option<String>,
}

fn identify(backends: &Backends, catalog: Option<&Catalog>, p: process::WindowedProcess) -> Identified {
    let probe = match process::probe(p.pid) {
        Ok(probe) => probe,
        Err(e) => return Identified { process: p, engine: None, info: None, probe_error: Some(e.to_string()) },
    };
    match backends.identify_packaged(&probe, &process::Live(p.pid), catalog) {
        Ok((id, _)) => Identified { process: p, engine: Some(id.engine), info: Some(id.info), probe_error: probe.module_read_error },
        Err(e) => Identified { process: p, engine: None, info: None, probe_error: Some(e.to_string()) },
    }
}

fn truncate(s: &str, max: usize) -> String {
    if s.chars().count() <= max {
        s.to_string()
    } else {
        s.chars().take(max - 1).chain(std::iter::once('…')).collect()
    }
}

fn cmd_list(json: bool, rest: &[String]) -> Result<(), Failure> {
    reject_unknown(rest, 0, &[])?;
    let backends = backends()?;
    let catalog = packages::catalog(&[])?;
    let rows: Vec<Identified> = process::list_windowed()?.into_iter().map(|p| identify(&backends, catalog.as_ref(), p)).collect();
    if json {
        println!("{}", serde_json::to_string(&json!({ "processes": rows })).unwrap());
        return Ok(());
    }
    println!("{:>7}  {:<28}  {:<18}  WINDOW", "PID", "PROCESS", "ENGINE");
    for r in &rows {
        let engine = match (&r.info, &r.probe_error) {
            (Some(i), _) => i.label.to_string(),
            (None, Some(_)) => "(unreadable)".to_string(),
            (None, None) => unreachable!("a row has an engine or a probe error"),
        };
        println!("{:>7}  {:<28}  {:<18}  {}", r.process.pid, truncate(&r.process.name, 28), engine, if r.process.window_unseen { "(not on this display)".to_string() } else { truncate(&r.process.title, 40) });
    }
    println!("\n{} processes. 'headstart-cli scan <pid>' shows the evidence.", rows.len());
    Ok(())
}

fn cmd_scan(json: bool, rest: &[String]) -> Result<(), Failure> {
    let pid = pid(rest, "scan")?;
    reject_unknown(rest, 1, &[])?;
    let backends = backends()?;
    let probe = process::probe(pid)?;
    let catalog = packages::catalog(&[])?;
    let (id, _) = backends.identify_packaged(&probe, &process::Live(pid), catalog.as_ref())?;
    let (m, info) = (id.engine, id.info);
    let installed_mod = engine::installed_mod(&probe, &|n| backends.is_ours(n));
    if json {
        println!(
            "{}",
            serde_json::to_string(&json!({
                "pid": pid,
                "engine": m,
                "info": info,
                "installed_mod": installed_mod,
                "refused": engine::refused_game(&probe).map(|why| why.to_string()),
                "probe": probe
            }))
                .unwrap()
        );
        return Ok(());
    }
    println!("PID {pid}");
    println!("  executable : {}", probe.executable_name);
    println!("  directory  : {}", probe.executable_directory.as_deref().unwrap_or("(unknown)"));
    if let Some(p) = &probe.product_name {
        println!("  product    : {p}");
    }
    if let Some(c) = &probe.company_name {
        println!("  company    : {c}");
    }
    println!("  engine     : {} (confidence {:?})", info.label, m.confidence);
    println!("  supported  : {}", if info.supported { "yes" } else { "no" });
    if let Some(file) = &installed_mod {
        println!("  mod        : a head-tracking mod is installed ({file})");
    }
    println!("  backend    : {}", info.backend);
    match &info.profile {
        Some(Profiled::Named { game, refused_anticheat: None, .. }) => println!("  profile    : {game}"),
        Some(Profiled::Named { game, refused_anticheat: Some(ac), .. }) => {
            println!("  profile    : {game}; it says the game has {ac}, so HeadStart never loads into it")
        }
        Some(Profiled::Untested) => println!("  profile    : none names this game; it is untested and runs on the engine's defaults"),
        Some(Profiled::Pending { reason }) => println!("  profile    : not known yet: {reason}"),
        None => {}
    }
    if let Some(why) = engine::refused_game(&probe) {
        println!("  refused    : {why}");
    }
    for e in &m.evidence {
        println!("  evidence   : {e}");
    }
    if let Some(e) = &probe.mark_read_error {
        println!("  warning    : {e}");
    }
    if let Some(e) = &probe.anticheat_read_error {
        println!("  warning    : {e}");
    }
    if let Some(b) = &probe.eos_anticheat {
        println!("  anti-cheat : Easy Anti-Cheat through Epic Online Services, started by {b}");
    }
    if let Some(e) = &probe.module_read_error {
        println!("  warning    : {e}");
    }
    println!("  modules    : {} read", probe.module_names.len());
    Ok(())
}

fn cmd_survey(json: bool, rest: &[String]) -> Result<(), Failure> {
    reject_unknown(rest, 0, &[])?;
    let backends = backends()?;
    let apps = headstart_core::stores::steam_apps().map_err(Error::Invalid)?;
    let rows: Vec<Surveyed> = apps.iter().map(|a| survey::survey_app(&backends, a)).collect();
    if json {
        println!("{}", serde_json::to_string(&json!({ "games": rows })).unwrap());
        return Ok(());
    }
    let (mut named, mut untested, mut held, mut unclaimed) = (0, 0, 0, 0);
    println!("{:<40}  {:<12}  {:<28}  EXECUTABLE", "GAME", "PROFILE", "ENGINE");
    for r in &rows {
        let (state, engine, exe) = match &r.verdict {
            Verdict::Claimed { exe, label, supported, profile, anticheat, .. } => {
                let refused = exe.file_name().and_then(|n| engine::refused_exe(&n.to_string_lossy())).is_some();
                let state = match (profile, supported, anticheat) {
                    _ if refused => {
                        held += 1;
                        "refused"
                    }
                    (Profiled::Named { refused_anticheat: Some(_), .. }, true, _) | (Profiled::Named { .. }, true, Some(_)) => {
                        held += 1;
                        "anti-cheat"
                    }
                    (Profiled::Named { .. }, true, _) => {
                        named += 1;
                        "named"
                    }
                    (_, false, _) => {
                        held += 1;
                        "no backend"
                    }
                    (Profiled::Untested, true, Some(_)) => {
                        held += 1;
                        "anti-cheat"
                    }
                    (Profiled::Untested, true, None) => {
                        untested += 1;
                        "untested"
                    }
                    (Profiled::Pending { .. }, true, _) => {
                        untested += 1;
                        "when running"
                    }
                };
                (state, label.clone(), Some(exe))
            }
            Verdict::Unclaimed { exe, engine } => {
                unclaimed += 1;
                ("-", engine.clone(), exe.as_ref())
            }
        };
        let exe = exe.and_then(|e| e.strip_prefix(&r.app.dir).ok()).map(|e| e.display().to_string()).unwrap_or_default();
        println!("{:<40}  {:<12}  {:<28}  {}", truncate(&r.app.name, 40), state, truncate(&engine, 28), exe);
    }
    println!(
        "\n{} games: {named} named by a profile, {untested} untested on a backend, {held} claimed but held back \
         (anti-cheat, refused, or no build of the backend for them), {unclaimed} on no backend.",
        rows.len()
    );
    println!("Read from the files on disk: a running game can load modules that change the answer.");
    Ok(())
}

/// The check Headstart makes before it turns a game on: is one of our old mods installed beside
/// it. Reads only; takes nothing out.
fn cmd_oldmods(json: bool, rest: &[String]) -> Result<(), Failure> {
    let pid = pid(rest, "oldmods")?;
    reject_unknown(rest, 1, &[])?;
    let exe = process::exe_path(pid)?;
    // %APPDATA% on Windows; on Linux the config folder, where nothing installs receipts.
    let appdata = dirs_config()?;
    let receipts = appdata.join("Lopari").join("receipts");
    let found = headstart_core::oldmods::find(&exe, &receipts)?;
    if json {
        let v = found.as_ref().map(|f| json!({ "names": f.names, "root": f.root, "loads": f.loads }));
        println!("{}", json!({ "pid": pid, "exe": exe, "found": v }));
    } else {
        match found {
            None => println!("PID {pid} ({}): no old head-tracking mod", exe.display()),
            Some(f) => println!("PID {pid} ({}): {} installed in {}, loading {}", exe.display(), f.names.join(" and "), f.root.display(), f.loads.join(", ")),
        }
    }
    Ok(())
}

/// Where Lopari keeps its receipts' folder: %APPDATA%, or the config folder on Linux.
fn dirs_config() -> Result<PathBuf, Failure> {
    #[cfg(windows)]
    let dir = std::env::var_os("APPDATA").map(PathBuf::from).ok_or_else(|| Error::Invalid("APPDATA is not set".into()));
    #[cfg(not(windows))]
    let dir = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config")))
        .ok_or_else(|| Error::Invalid("neither XDG_CONFIG_HOME nor HOME is set".into()));
    Ok(dir?)
}

/// On Linux the window manager places a game's window, and Headstart leaves it there.
#[cfg(not(windows))]
fn cmd_centre(_json: bool, rest: &[String]) -> Result<(), Failure> {
    pid(rest, "centre")?;
    reject_unknown(rest, 1, &[])?;
    Err(Error::Invalid("HeadStart centres game windows on Windows only; on Linux the window manager places them".into()).into())
}

/// Headstart's window centring, once, on a running game: what it does to a game it turns on.
#[cfg(windows)]
fn cmd_centre(json: bool, rest: &[String]) -> Result<(), Failure> {
    let pid = pid(rest, "centre")?;
    reject_unknown(rest, 1, &[])?;
    headstart_core::window_place::watch_player_moves()?;
    let mut placer = headstart_core::window_place::Placer::default();
    // Placed once the window reads the same on two looks.
    let mut placed = placer.step(&[pid]);
    for _ in 0..10 {
        if !placed.is_empty() {
            break;
        }
        std::thread::sleep(Duration::from_secs(1));
        placed = placer.step(&[pid]);
    }
    if let Some(r) = placed.into_iter().next() {
        let line = match r {
            Ok(headstart_core::window_place::Placed::Moved { from, to, .. }) => json!({ "pid": pid, "moved": { "from": from, "to": to } }),
            Ok(headstart_core::window_place::Placed::Left { why, .. }) => json!({ "pid": pid, "left": why }),
            Err((_, e)) => return Err(e.into()),
        };
        if json {
            println!("{line}");
        } else {
            println!("PID {pid}: {line}");
        }
        return Ok(());
    }
    if json {
        println!("{}", json!({ "pid": pid, "waiting": "no visible window, or it is minimized" }));
    } else {
        println!("PID {pid}: no visible window, or it is minimized");
    }
    Ok(())
}

fn cmd_status(json: bool, rest: &[String]) -> Result<(), Failure> {
    let pid = pid(rest, "status")?;
    reject_unknown(rest, 1, &["--dll"])?;
    let dll = match option(rest, "--dll")? {
        Some(p) => PathBuf::from(p),
        None => bundled_dll(pid)?,
    };
    let loaded = inject::is_loaded(pid, &dll)?;
    let dll = inject::loaded_dll(pid, &dll)?;
    let log = backend::log_path(&dll, &process::exe_path(pid)?, pid)?;
    // A log left by an earlier run of the game says nothing about this one.
    let status: Option<Status> = if loaded { backend::read_status(&log)? } else { None };
    if json {
        println!("{}", serde_json::to_string(&json!({ "pid": pid, "loaded": loaded, "log": log, "status": status })).unwrap());
        return Ok(());
    }
    println!("PID {pid}: backend {}", if loaded { "loaded" } else { "not loaded" });
    if let Some(s) = status {
        println!("  phase : {}", serde_json::to_value(&s.phase).unwrap()["state"].as_str().unwrap());
        match &s.phase {
            backend::Phase::Stopped { reason } | backend::Phase::Fatal { reason } => println!("  why   : {reason}"),
            _ => {}
        }
        match &s.view {
            Some(backend::View::Applied) => println!("  view  : head pose applied"),
            Some(backend::View::Clean { reason, .. }) => println!("  view  : game's own view, {reason}"),
            None => {}
        }
        if let Some(l) = &s.last_line {
            println!("  last  : {l}");
        }
    }
    println!("  log   : {}", log.display());
    Ok(())
}

fn cmd_track(json: bool, rest: &[String]) -> Result<(), Failure> {
    reject_unknown(rest, 0, &["--port"])?;
    let port = port(rest)?.unwrap_or(opentrack::DEFAULT_PORT);
    let rx = Receiver::start(port, Vec::new())
        .map_err(|e| Error::Io { what: format!("listening for the tracker on UDP port {port}"), source: e })?;
    if !json {
        println!("Listening for OpenTrack on UDP port {port}. Ctrl+C stops.");
    }
    let mut last = 0u64;
    loop {
        std::thread::sleep(Duration::from_millis(50));
        let s = rx.state();
        if json {
            if s.packets != last {
                last = s.packets;
                println!("{}", serde_json::to_string(&s).unwrap());
            }
        } else if let Some(p) = s.pose {
            print!(
                "\r[{}] yaw {:+06.1} pitch {:+06.1} roll {:+06.1}  x {:+06.1} y {:+06.1} z {:+06.1} cm   ",
                if s.live { "live " } else { "stale" },
                p.yaw, p.pitch, p.roll, p.x, p.y, p.z
            );
            use std::io::Write;
            std::io::stdout().flush().unwrap();
        }
    }
}

/// `content check --profiles <pack> [--engines <pack>]`: whether the Headstart this is in can use
/// a content release, put together as the app does.
fn cmd_content(json: bool, rest: &[String]) -> Result<(), Failure> {
    if rest.first().map(String::as_str) != Some("check") {
        return Err(Failure::Usage("content has one command, check".into()));
    }
    reject_unknown(rest, 1, &["--profiles", "--engines"])?;
    let profiles = option(rest, "--profiles")?.ok_or_else(|| Failure::Usage("content check needs --profiles".into()))?;
    let installed = backend_folder()?;
    let engines = match option(rest, "--engines")? {
        Some(pack) => content::Engines::Pack(Path::new(pack)),
        None => content::Engines::Folder(installed.clone()),
    };
    let dir = std::env::temp_dir().join(format!("headstart-content-check-{}", std::process::id()));
    let checked = content::assemble(&dir, Path::new(profiles), engines, &installed).and_then(|()| content::load(&dir));
    let tidied = std::fs::remove_dir_all(&dir).map_err(|e| Error::Io { what: format!("deleting {}", dir.display()), source: e });
    let backends = checked?;
    tidied?;
    let games: usize = backends.list.iter().map(|b| b.profiles.len()).sum();
    if json {
        println!("{}", json!({ "backends": backends.list.len(), "profiles": games }));
    } else {
        println!("HeadStart {} can use it: {} backends, {games} profiles.", env!("CARGO_PKG_VERSION"), backends.list.len());
    }
    Ok(())
}

fn run(args: Args) -> Result<(), Failure> {
    match args.command.as_str() {
        "list" => cmd_list(args.json, &args.rest),
        "scan" => cmd_scan(args.json, &args.rest),
        "inject" => load::cmd_inject(args.json, &args.rest),
        "package" => packages::cmd_package(args.json, &args.rest),
        "catalog" => packages::cmd_catalog(args.json, &args.rest),
        "play" => load::cmd_play(args.json, &args.rest),
        "status" => cmd_status(args.json, &args.rest),
        "centre" => cmd_centre(args.json, &args.rest),
        #[cfg(target_os = "linux")]
        "flatpak-allow" => {
            reject_unknown(&args.rest, 1, &[])?;
            let app = headstart_core::sandbox::allow(pid(&args.rest, "flatpak-allow")?)?;
            if args.json {
                println!("{}", json!({ "app": app }));
            } else {
                println!("{app} may see HeadStart's folders from its next start. Close it, and start it again.");
            }
            Ok(())
        }
        "oldmods" => cmd_oldmods(args.json, &args.rest),
        "survey" => cmd_survey(args.json, &args.rest),
        // Not in the help: the content release workflow's check of what it built, run by the
        // released headstart-cli.
        "content" => cmd_content(args.json, &args.rest),
        "track" => cmd_track(args.json, &args.rest),
        // Not in the help: Headstart on Linux runs this build in a game's Wine session to load
        // the backend there (headstart-core's inject_linux.rs).
        #[cfg(windows)]
        "wine-load" => cmd_wine_load(args.json, &args.rest),
        // Not in the help: Headstart runs this as root, through pkexec, to install its .deb or .rpm.
        #[cfg(target_os = "linux")]
        "install-update" => {
            reject_unknown(&args.rest, 2, &[])?;
            let [catalog, package] = args.rest.as_slice() else {
                return Err(Failure::Usage("install-update takes the catalog's folder and a .deb or .rpm".into()));
            };
            let version = headstart_core::update_linux::install_package(Path::new(catalog), Path::new(package), env!("CARGO_PKG_VERSION"))?;
            println!("HeadStart {version} is installed.");
            Ok(())
        }
        // Not in the help: Headstart runs these as administrator or root to set HeadStart Camera
        // up, and its uninstallers to take it out again.
        #[cfg(target_os = "linux")]
        "camera-install" => {
            reject_unknown(&args.rest, 0, &[])?;
            match headstart_camera::linux::setup::install().map_err(Failure::Camera)? {
                headstart_camera::linux::setup::Installed::ForGood => println!("HeadStart Camera is set up."),
                headstart_camera::linux::setup::Installed::UntilRestart => {
                    println!("HeadStart Camera is set up until this computer restarts, as v4l2loopback has options of your own under /etc/modprobe.d.");
                }
            }
            Ok(())
        }
        #[cfg(target_os = "linux")]
        "camera-remove" => {
            reject_unknown(&args.rest, 0, &[])?;
            match headstart_camera::linux::setup::remove().map_err(Failure::Camera)? {
                headstart_camera::linux::setup::Removed::Now => println!("HeadStart Camera is gone."),
                headstart_camera::linux::setup::Removed::AtRestart => println!("An app has HeadStart Camera open, so it goes when this computer restarts."),
            }
            Ok(())
        }
        #[cfg(windows)]
        "camera-install" => {
            reject_unknown(&args.rest, 0, &[])?;
            let dll = option_env!("HEADSTART_CAMERA_DLL_DIGEST").ok_or_else(|| Failure::Camera("this headstart-cli was built without HeadStart Camera: use the one from pixi run build-cli".into()))?;
            headstart_camera::windows::setup::install(dll).map_err(Failure::Camera)?;
            println!("HeadStart Camera is set up.");
            Ok(())
        }
        // `--firewall` takes the firewall's rule out too, so the uninstaller asks for an
        // administrator once.
        #[cfg(windows)]
        "camera-remove" => {
            let (firewall, rest) = take_flag(&args.rest, "--firewall");
            reject_unknown(&rest, 0, &[])?;
            let rule = if firewall { remove_firewall_rule() } else { Ok(()) };
            match headstart_camera::windows::setup::remove().map_err(Failure::Camera)? {
                headstart_camera::windows::setup::Removed::Now => println!("HeadStart Camera is gone."),
                headstart_camera::windows::setup::Removed::AtRestart => println!("Windows has HeadStart Camera's DLL open, and deletes it when this PC restarts."),
            }
            rule
        }
        // Not in the help: Headstart runs the first as administrator to let trackers on other
        // devices through Windows Firewall, and its uninstaller the others.
        #[cfg(windows)]
        "firewall-allow" => {
            reject_unknown(&args.rest, 0, &[])?;
            headstart_firewall::allow(&headstart_exe()?).map_err(Failure::Firewall)?;
            println!("Windows Firewall lets HeadStart receive.");
            Ok(())
        }
        #[cfg(windows)]
        "firewall-remove" => {
            reject_unknown(&args.rest, 0, &[])?;
            remove_firewall_rule()
        }
        #[cfg(windows)]
        "firewall-check" => {
            reject_unknown(&args.rest, 0, &[])?;
            let there = headstart_firewall::has_rule(&headstart_exe()?).map_err(Failure::Firewall)?;
            println!("{}", if there { "rule" } else { "no rule" });
            Ok(())
        }
        // Not in the help: Headstart's uninstaller runs it, as the plugin these games load is
        // otherwise taken out only by a running Headstart.
        #[cfg(windows)]
        "plugin-remove" => {
            reject_unknown(&args.rest, 0, &[])?;
            remove_plugins()
        }
        "version" => {
            let v = env!("CARGO_PKG_VERSION");
            if args.json {
                println!("{}", json!({ "version": v }));
            } else {
                println!("headstart-cli {v}");
            }
            Ok(())
        }
        "help" | "-h" | "--help" => {
            println!("{HELP}");
            Ok(())
        }
        other => Err(Failure::Usage(format!("unknown command '{other}'; run 'headstart-cli help'"))),
    }
}

/// The Headstart this headstart-cli came with. Never an argument: this runs as administrator.
#[cfg(windows)]
fn headstart_exe() -> Result<PathBuf, Failure> {
    let cli = std::env::current_exe().map_err(|e| Error::Io { what: "locating headstart-cli".into(), source: e })?;
    Ok(cli.with_file_name("headstart.exe"))
}

#[cfg(windows)]
fn remove_firewall_rule() -> Result<(), Failure> {
    headstart_firewall::remove(&headstart_exe()?).map_err(Failure::Firewall)?;
    println!("Windows Firewall's rule for HeadStart is gone.");
    Ok(())
}

/// `wine-load --exe <unix path> --started <ticks> --dll <unix path> --load-as <windows path>`:
/// loads the backend into the game in this Wine session that runs `--exe` and started nearest
/// `--started`, and prints its Windows process id.
#[cfg(windows)]
fn cmd_wine_load(json: bool, rest: &[String]) -> Result<(), Failure> {
    use headstart_core::wine_load::{self, Game};
    reject_unknown(rest, 0, &["--exe", "--started", "--dll", "--load-as"])?;
    let need = |name: &str| -> Result<String, Failure> {
        Ok(option(rest, name)?.ok_or_else(|| Failure::Usage(format!("wine-load needs {name}")))?.to_string())
    };
    let exe = need("--exe")?;
    let started = need("--started")?.parse::<u64>().map_err(|_| Failure::Usage("--started is a FILETIME tick count".into()))?;
    let pid = wine_load::load(&Game { exe: &exe, started }, &need("--dll")?, &need("--load-as")?)?;
    if json {
        println!("{}", json!({ "windows_pid": pid }));
    } else {
        println!("Loaded into Windows process {pid}.");
    }
    Ok(())
}

fn error_kind(e: &Error) -> &'static str {
    match e {
        Error::Os { .. } => "os",
        Error::Io { .. } => "io",
        Error::AlreadyLoaded { .. } => "already-loaded",
        Error::LoadTimedOut { .. } => "timed-out",
        Error::FlatpakClosed { .. } => "flatpak-closed",
        Error::Invalid(_) => "invalid",
    }
}

fn main() -> ExitCode {
    let raw: Vec<String> = std::env::args().skip(1).collect();
    let json = raw.iter().any(|a| a == "--json");
    let result = parse_args(raw).map_err(Failure::from).and_then(run);
    let (kind, message, code) = match result {
        Ok(()) => return ExitCode::SUCCESS,
        Err(Failure::Usage(m)) => ("usage", m, 2),
        Err(Failure::Core(e)) => (error_kind(&e), e.to_string(), 1),
        Err(Failure::Camera(m)) => ("camera", m, 1),
        #[cfg(windows)]
        // The code is all that crosses back to the Headstart that had this run as administrator.
        Err(Failure::Firewall(e)) => ("firewall", e.to_string(), e.code().0),
    };
    if json {
        println!("{}", json!({ "error": { "kind": kind, "message": message } }));
    } else {
        eprintln!("error: {message}");
    }
    std::process::exit(code)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn truncation_counts_characters() {
        assert_eq!(truncate("ééééé", 3), "éé…");
        assert_eq!(truncate("abc", 3), "abc");
    }
}
