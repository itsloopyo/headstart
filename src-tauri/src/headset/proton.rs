// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::io::{self, BufRead, BufReader, Write};
use std::os::fd::AsRawFd;
use std::process::{Command, Stdio};
use std::sync::Arc;
use std::sync::mpsc::{self, RecvTimeoutError, Sender};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_headset::proton::{Options, State};
use parking_lot::Mutex;

use super::{HeadsetView, Holder, Wanted};
use crate::applog;

pub(super) struct Session {
    pub pid: u32,
    state: Arc<Mutex<State>>,
    options: Arc<Mutex<Options>>,
    stop: Sender<()>,
    worker: Option<JoinHandle<()>>,
}

impl Wanted {
    fn options(&self) -> Options {
        let pid = self.games[0];
        Options {
            percent: self.percent,
            turn_at: self.turn_at,
            height: self.height,
            seated: self.seated.contains(&pid),
            full_size: self.full_size.contains(&pid),
        }
    }
}

pub(super) fn start(wanted: &Wanted) -> Result<Holder, String> {
    let pid = wanted.games[0];
    let mut command = headstart_core::inject::headset_command(pid).map_err(|e| e.to_string())?;
    let runtime_set = std::env::var_os("XR_RUNTIME_JSON").is_some() || command.get_envs().any(|(key, _)| key == "XR_RUNTIME_JSON");
    if !runtime_set {
        let config = dirs::config_dir().ok_or("no Linux configuration folder")?;
        if !config.join("openxr/1/active_runtime.json").exists() && !std::path::Path::new("/etc/xdg/openxr/1/active_runtime.json").exists() {
            if let Some(runtime) = headstart_headset::vrpath::runtime(&headstart_headset::vrpath::file_in(&config))? {
                command.env("XR_RUNTIME_JSON", runtime.join("steamxr_linux64.json"));
            }
        }
    }
    Session::launch(command, pid, wanted.options()).map(Holder::Proton).map_err(|e| e.to_string())
}

impl Session {
    fn launch(mut command: Command, pid: u32, initial: Options) -> std::io::Result<Self> {
        let options = Arc::new(Mutex::new(initial));
        let state = Arc::new(Mutex::new(State::Starting));
        let (stop, requests) = mpsc::channel();
        let worker = {
            let options = options.clone();
            let state = state.clone();
            std::thread::Builder::new().name("proton-vr".into()).spawn(move || {
                match exchange(&mut command, pid, &options, &state, requests) {
                    Ok(()) => applog::line("the Proton VR helper stopped"),
                    Err(e) => {
                        applog::line(&format!("Proton VR: {e}"));
                        *state.lock() = State::Failed(e.to_string());
                    }
                }
            })?
        };
        Ok(Self { pid, options, state, stop, worker: Some(worker) })
    }

    pub fn update(&self, wanted: &Wanted) {
        *self.options.lock() = wanted.options();
    }

    pub fn view(&self) -> HeadsetView {
        let mut state = self.state.lock().clone();
        match &mut state {
            State::Inside(pid) | State::Flat(pid) | State::OnScreen(pid) | State::NoPicture(pid) => *pid = self.pid,
            _ => {}
        }
        HeadsetView::of_inside(state)
    }

    pub fn inside(&self) -> bool {
        matches!(*self.state.lock(), State::Inside(_) | State::Flat(_))
    }

    pub fn stop(&self) {
        if self.stop.send(()).is_err() {
            applog::line("the Proton VR helper had already ended");
        }
    }

    pub fn ended(&mut self) -> bool {
        if self.worker.as_ref().is_some_and(|worker| !worker.is_finished()) {
            return false;
        }
        if let Some(worker) = self.worker.take() {
            worker.join().unwrap();
        }
        true
    }

    pub fn wait(&mut self, most: Duration) -> bool {
        let since = Instant::now();
        while !self.ended() {
            if since.elapsed() >= most {
                return false;
            }
            std::thread::sleep(Duration::from_millis(5));
        }
        true
    }
}

fn game_overlay_visible(overlays: &str, id: u32) -> bool {
    let theater = format!("valve.steam.desktopgame.{id}");
    let overlay = format!("valve.steam.gamepadui.appoverlay.{id}.");
    overlays.lines().any(|line| {
        let Some((key, details)) = line.strip_prefix('\'').and_then(|line| line.split_once("' -- ")) else {
            return false;
        };
        (key == theater || key.strip_prefix(&overlay).is_some_and(|pid| pid.parse::<u32>().is_ok()))
            && details.contains(" visible VROverlayType_Dashboard_Main ")
    })
}

fn hide_dashboard(game: Option<u32>, requested: Instant) -> Result<(), String> {
    let config = dirs::config_dir().ok_or("no Linux configuration folder")?;
    let runtime = headstart_headset::vrpath::runtime(&headstart_headset::vrpath::file_in(&config))?.ok_or("SteamVR runtime folder not found")?;
    let tool = runtime.join("bin/linux64/vrcmd");
    let run = |arg: &str| {
        let output = Command::new(&tool).arg(arg).output().map_err(|e| format!("{} {arg}: {e}", tool.display()))?;
        if !output.status.success() {
            return Err(format!("{} {arg} exited with {}: {}", tool.display(), output.status, String::from_utf8_lossy(&output.stderr)));
        }
        Ok(output.stdout)
    };
    if let Some(pid) = game {
        let exe = headstart_core::process::exe_path(pid).map_err(|e| e.to_string())?;
        let Some(app) = headstart_core::stores::steam_app_id(&exe)? else { return Ok(()) };
        if !game_overlay_visible(&String::from_utf8_lossy(&run("--overlays")?), app.id) {
            return Ok(());
        }
    }
    if requested.elapsed() >= Duration::from_millis(400) {
        return Ok(());
    }
    run("--hidedashboard")?;
    applog::line("Proton VR: asked SteamVR to hide the startup dashboard");
    Ok(())
}

fn exchange(command: &mut Command, pid: u32, options: &Mutex<Options>, state: &Mutex<State>, stop: mpsc::Receiver<()>) -> std::io::Result<()> {
    let mut child = command.stdin(Stdio::piped()).stdout(Stdio::piped()).spawn()?;
    let mut input = child.stdin.take().unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let result = (|| {
        // Wine can stall before the first reply, or leave a partial line in the pipe.
        // Only this worker reads it, and it must still hear a request to shut down.
        let fd = output.get_ref().as_raw_fd();
        if unsafe { libc::fcntl(fd, libc::F_SETFL, libc::O_NONBLOCK) } == -1 {
            return Err(io::Error::last_os_error());
        }
        let mut line = Vec::new();
        let mut sent = None;
        loop {
            if sent.is_none() {
                let request = options.lock().clone();
                writeln!(input, "{}", serde_json::to_string(&request)?)?;
                sent = Some(Instant::now());
            }
            loop {
                match output.read_until(b'\n', &mut line) {
                    Ok(0) => return Err(io::Error::other("the Proton VR helper closed its output")),
                    Err(e) if e.kind() == io::ErrorKind::WouldBlock => break,
                    Err(e) => return Err(e),
                    Ok(_) => {}
                }
                let text = String::from_utf8_lossy(&line);
                if let Some(value) = text.strip_prefix("HeadStartVR ") {
                    *state.lock() = serde_json::from_str(value)?;
                    line.clear();
                    sent = None;
                    break;
                }
                if matches!(text.trim_end(), "HeadStartResume" | "HeadStartGameOverlay") {
                    let game = (text.trim_end() == "HeadStartGameOverlay").then_some(pid);
                    let requested = Instant::now();
                    // The SteamVR utility must not hold up headset updates or shutdown.
                    if let Err(e) = std::thread::Builder::new().name("vr-resume".into()).spawn(move || {
                        if let Err(e) = hide_dashboard(game, requested) {
                            applog::line(&format!("Proton VR: could not dismiss the startup dashboard: {e}"));
                        }
                    }) {
                        applog::line(&format!("Proton VR: could not start the dashboard worker: {e}"));
                    }
                    line.clear();
                    continue;
                }
                if let Some(reason) = text.strip_prefix("HeadStartError ") {
                    return Err(io::Error::other(reason.trim().to_owned()));
                }
                applog::line(&format!("Proton VR: {}", text.trim_end()));
                line.clear();
            }
            if sent.is_some_and(|at| at.elapsed() >= Duration::from_secs(30)) {
                return Err(io::Error::other("the Proton VR helper did not answer within 30 seconds"));
            }
            if stop.recv_timeout(Duration::from_millis(50)) != Err(RecvTimeoutError::Timeout) {
                return Ok(());
            }
        }
    })();
    drop(input);
    let since = Instant::now();
    loop {
        if let Some(status) = child.try_wait()? {
            result?;
            return if status.success() { Ok(()) } else { Err(io::Error::other(format!("Proton VR helper exited with {status}"))) };
        }
        if since.elapsed() >= Duration::from_millis(1500) {
            child.kill()?;
            child.wait()?;
            result?;
            return Err(io::Error::other("the Proton VR helper was terminated after it did not stop"));
        }
        std::thread::sleep(Duration::from_millis(10));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_current_games_visible_dashboard_panel_matches() {
        let theater = "'valve.steam.desktopgame.548430' -- 'Deep Rock Galactic', size=2560x1440 visible VROverlayType_Dashboard_Main flags=0x23c28040";
        let overlay = "'valve.steam.gamepadui.appoverlay.548430.35575' -- 'VR Game Overlay', visible VROverlayType_Dashboard_Main flags=0x69a28000";
        assert!(game_overlay_visible(theater, 548430));
        assert!(game_overlay_visible(overlay, 548430));
        assert!(!game_overlay_visible(theater, 54843));
        assert!(!game_overlay_visible(overlay, 54843));
        assert!(!game_overlay_visible(&theater.replace(" visible", " not_visible"), 548430));
        assert!(!game_overlay_visible(&overlay.replace("35575", "35575.thumb"), 548430));
        assert!(!game_overlay_visible(&theater.replace("desktopgame.548430", "desktop"), 548430));
    }

    fn wanted(pid: u32) -> Wanted {
        Wanted { way: super::super::Way::Inside, games: vec![pid], percent: Some(80), turn_at: 15, height: 5, seated: vec![], full_size: vec![pid] }
    }

    #[test]
    fn the_helper_reports_the_linux_game_and_exits_on_shutdown() {
        let mut command = Command::new("sh");
        command.args(["-c", r#"while read -r options; do
            case "$options" in
                *'"percent":80'*'"full_size":true'*) echo 'HeadStartVR {"Inside":304}' ;;
                *) exit 2 ;;
            esac
        done"#]);
        let mut session = Session::launch(command, 12500, wanted(12500).options()).unwrap();
        let since = Instant::now();
        while !session.inside() {
            assert!(since.elapsed() < Duration::from_secs(3), "{:?}", session.view());
            std::thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(session.view(), HeadsetView::Inside { pid: 12500 });
        session.stop();
        assert!(session.wait(Duration::from_secs(2)));
        assert!(!matches!(session.view(), HeadsetView::Failed { .. }));
    }

    #[test]
    fn a_helper_that_never_answers_cannot_hold_the_next_session() {
        let mut command = Command::new("sleep");
        command.arg("30");
        let mut session = Session::launch(command, 1, wanted(1).options()).unwrap();
        session.stop();
        assert!(session.wait(Duration::from_secs(3)));
        assert!(matches!(session.view(), HeadsetView::Failed { reason } if reason.contains("terminated")));
    }

    #[test]
    fn a_startup_error_reaches_the_settings_page() {
        let mut command = Command::new("sh");
        command.args(["-c", "read -r options; echo 'HeadStartError missing runtime'; exit 1"]);
        let mut session = Session::launch(command, 1, wanted(1).options()).unwrap();
        assert!(session.wait(Duration::from_secs(3)));
        assert_eq!(session.view(), HeadsetView::Failed { reason: "missing runtime".into() });
    }

    #[test]
    #[ignore = "needs a running Proton game and headset"]
    fn proton_session() {
        let pid = std::env::var("HEADSTART_TEST_GAME_PID").unwrap().parse().unwrap();
        let mut holder = start(&wanted(pid)).unwrap();
        let since = Instant::now();
        while since.elapsed() < Duration::from_secs(10) {
            eprintln!("{:?}", holder.view(false));
            std::thread::sleep(Duration::from_millis(500));
        }
        let view = holder.view(false);
        holder.stop();
        assert!(holder.wait(Duration::from_secs(5)));
        assert!(matches!(view, HeadsetView::Inside { .. } | HeadsetView::OnScreen { .. } | HeadsetView::Resting), "{view:?}");
    }
}
