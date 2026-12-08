// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Mouse look for the one game the user started it in: a thread that sends the head's
//! turn as mouse movement while that game is in front, and gives the view back when it
//! stops.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_core::freelook::{os, Freelook, Tuning, STALE_MS};
use headstart_core::opentrack::Sample;
use headstart_core::locale::Msg;
use headstart_core::{msg, process};
use parking_lot::Mutex;
use serde::Serialize;
use tauri::{AppHandle, Manager, State};

use crate::games::backends;
use crate::{settings, App};

/// About the rate generic-freelook-headtracking sends at.
const TICK: Duration = Duration::from_millis(4);

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct View {
    pub pid: u32,
    pub tuning: Tuning,
    /// Why nothing is sent right now, while that is so.
    pub held: Option<Msg>,
    /// Why mouse look ended, once it has.
    pub ended: Option<Msg>,
}

pub struct Runner {
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
    view: Arc<Mutex<View>>,
}

impl Runner {
    /// `latest` reads player one's tracker: its newest packet, with the pose Headstart shows.
    pub fn start(pid: u32, tuning: Tuning, latest: impl Fn() -> Option<Sample> + Send + 'static) -> std::io::Result<Self> {
        let stop = Arc::new(AtomicBool::new(false));
        let view = Arc::new(Mutex::new(View { pid, tuning, held: None, ended: None }));
        let thread = {
            let (stop, view) = (stop.clone(), view.clone());
            std::thread::Builder::new().name("mouse-look".into()).spawn(move || {
                let ended = run(pid, tuning, &stop, &view, latest);
                view.lock().ended = Some(ended);
            })?
        };
        Ok(Runner { stop, thread: Some(thread), view })
    }

    pub fn view(&self) -> View {
        self.view.lock().clone()
    }

    pub fn pid(&self) -> u32 {
        self.view.lock().pid
    }

    pub fn running(&self) -> bool {
        self.view.lock().ended.is_none()
    }
}

impl Drop for Runner {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(t) = self.thread.take() {
            t.join().expect("the mouse look thread panicked");
        }
    }
}

/// The counts a new sample sends. A sample whose tracker recentered since the last one sends
/// none: it would otherwise turn the game's view, and its aim, by the old offset.
fn take(look: &mut Freelook, last: &mut Option<Sample>, sample: Sample) -> Option<(i32, i32)> {
    let recentered = last.is_some_and(|l| l.recenters != sample.recenters);
    *last = Some(sample);
    if recentered {
        look.recentered(sample.pose.yaw, sample.pose.pitch);
        return None;
    }
    Some(look.step(sample.pose.yaw, sample.pose.pitch))
}

fn run(
    pid: u32,
    tuning: Tuning,
    stop: &AtomicBool,
    view: &Mutex<View>,
    latest: impl Fn() -> Option<Sample>,
) -> Msg {
    let mut look = Freelook::new(tuning);
    let mut last: Option<Sample> = None;
    let mut alive_checked = Instant::now();
    let hold = |why: Option<Msg>| view.lock().held = why;
    loop {
        if stop.load(Ordering::Relaxed) {
            break;
        }
        std::thread::sleep(TICK);
        if alive_checked.elapsed() > Duration::from_secs(1) {
            if process::exe_path(pid).is_err() {
                return msg!("play.mouse_look.closed");
            }
            alive_checked = Instant::now();
        }
        if process::foreground_pid() != Some(pid) {
            hold(Some(msg!("play.mouse_look.not_in_front")));
            continue;
        }
        if tuning.pause_on_cursor {
            match os::cursor_showing() {
                Ok(true) => {
                    hold(Some(msg!("play.mouse_look.cursor")));
                    continue;
                }
                Ok(false) => {}
                Err(e) => return e.into(),
            }
        }
        let Some(sample) = latest() else {
            hold(Some(msg!("play.mouse_look.no_data")));
            continue;
        };
        if sample.at.elapsed().as_millis() > STALE_MS {
            hold(Some(msg!("play.mouse_look.quiet")));
            continue;
        }
        if last.is_some_and(|l| l.packet == sample.packet) {
            continue;
        }
        hold(None);
        let Some((dx, dy)) = take(&mut look, &mut last, sample) else { continue };
        if let Err(e) = os::send_mouse(dx, dy) {
            return e.into();
        }
    }
    // The view goes back to where it was only while the game can take the move.
    if process::foreground_pid() == Some(pid) {
        let (dx, dy) = look.back();
        if let Err(e) = os::send_mouse(dx, dy) {
            return msg!("play.mouse_look.not_turned_back").because(e);
        }
    }
    msg!("play.mouse_look.stopped")
}

/// The settings key for a game's mouse look tuning.
fn mouse_look_key(pid: u32) -> Result<String, String> {
    let exe = process::exe_path(pid).map_err(|e| e.to_string())?;
    Ok(exe.file_name().ok_or_else(|| format!("{} names no file", exe.display()))?.to_string_lossy().to_lowercase())
}

#[tauri::command]
pub fn mouse_look_tuning(state: State<'_, App>, pid: u32) -> Result<MouseLookSettings, String> {
    let exe = mouse_look_key(pid)?;
    let values = state.settings_with(|f| f.mouse_look(&exe))?;
    Ok(MouseLookSettings { exe, values })
}

/// A game's mouse look tuning, with the key the page's edits name it by.
#[derive(Serialize)]
pub struct MouseLookSettings {
    exe: String,
    #[serde(flatten)]
    values: settings::MouseLookValues,
}

/// Starts mouse look in a game no backend can load into, ending it in any other game
/// first, with the game's tuning from the settings.
#[tauri::command]
pub async fn start_mouse_look(app: AppHandle, pid: u32) -> Result<View, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        let key = mouse_look_key(pid)?;
        let tuning: Tuning = app.state::<App>().settings_with(|f| f.mouse_look(&key).tuning)?;
        let probe = process::probe(pid).map_err(|e| e.to_string())?;
        let catalog = app.state::<crate::packages::Packages>().catalog();
        let (id, _) = backends(&app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
        if id.dll.is_some() {
            return Err(msg!("play.mouse_look.backend", engine = &id.info.label));
        }
        let state = app.state::<App>();
        *state.mouse_look.lock() = None;
        let reader = app.clone();
        let runner = Runner::start(pid, tuning, move || reader.state::<App>().pose(0))
            .map_err(|e| format!("starting mouse look: {e}"))?;
        let view = runner.view();
        *state.mouse_look.lock() = Some(runner);
        state.reconcile();
        Ok(view)
    })
    .await
    .map_err(|e| Msg::from(e.to_string()))?
}

#[tauri::command]
pub async fn stop_mouse_look(app: AppHandle) -> Result<(), String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || stop(&app.state::<App>()))
    .await
    .map_err(|e| e.to_string())
}

pub fn stop(state: &App) {
    let runner = state.mouse_look.lock().take();
    drop(runner);
    state.reconcile();
}

#[tauri::command]
pub fn mouse_look_state(state: State<'_, App>) -> Result<Option<View>, String> {
    state.ready()?;
    Ok(state.mouse_look.lock().as_ref().map(Runner::view))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::smoothing::PlayerFilter;
    use headstart_core::opentrack::{parse_packet, recenter_counter, RecenterCount};
    use headstart_webcam::broadcast::{Encoder, PACKET_SIZE_WITH_TRAILER};

    /// The webcam's packets as the receiver numbers and counts them, one every 16.7 ms on an
    /// explicit clock, so the test does not ride on the machine's timing.
    struct Wire {
        encoder: Encoder,
        recenters: RecenterCount,
        packets: u64,
        start: Instant,
    }

    impl Wire {
        fn send(&mut self, yaw: f64, count: u64) -> Vec<Sample> {
            let mut out = [0u8; PACKET_SIZE_WITH_TRAILER];
            (0..count)
                .map(|_| {
                    let n = self.encoder.encode([0.0, 0.0, 0.0, yaw, 0.0, 0.0], &mut out);
                    let gap = (self.packets > 0).then_some(Duration::from_micros(16_667));
                    self.recenters.take(recenter_counter(&out[..n]), gap);
                    self.packets += 1;
                    Sample {
                        pose: parse_packet(&out[..n]).unwrap(),
                        at: self.start + Duration::from_micros(16_667 * self.packets),
                        packet: self.packets,
                        recenters: self.recenters.count(),
                    }
                })
                .collect()
        }
    }

    #[test]
    fn a_webcam_recenter_sends_no_counts_and_the_view_stays() {
        let mut wire = Wire { encoder: Encoder::default(), recenters: RecenterCount::default(), packets: 0, start: Instant::now() };
        let mut filter = PlayerFilter::default();
        let mut look = Freelook::new(Tuning::default());
        let mut reference = Freelook::new(Tuning::default());
        let mut last = None;

        let first = take(&mut look, &mut last, filter.take(&wire.send(10.0, 3), false, 0.0).unwrap());
        assert_eq!(first, Some(reference.step(10.0, 0.0)));

        // A press: the webcam's next poses read from the new centre, with its trailer burst.
        wire.encoder.signal_recenter(30);
        let sample = filter.take(&wire.send(0.0, 3), false, 0.0).unwrap();
        assert_eq!(sample.recenters, 1, "the trailer was counted");
        assert_eq!(take(&mut look, &mut last, sample), None, "no counts for the recenter's step");

        // Turning 5 degrees from the new centre sends 5 degrees, not the old offset back.
        let (dx, _) = take(&mut look, &mut last, filter.take(&wire.send(5.0, 1), false, 0.0).unwrap()).unwrap();
        let mut five = Freelook::new(Tuning::default());
        assert_eq!(dx, five.step(5.0, 0.0).0);
        assert_ne!(dx, 0);
    }
}
