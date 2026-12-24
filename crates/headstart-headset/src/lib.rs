// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A game in a headset, in one of two ways. In both the game shares one picture holding both eyes,
//! and the headset's own software is loaded here, never in the game.
//!
//! [`Headset`] puts the picture on a screen through SteamVR, and sends the headset's movement as
//! head tracking over OpenTrack UDP. [`vr::Vr`] has the player inside the game through OpenXR.

pub mod head;
pub mod picture;
pub mod screen;
#[cfg(windows)]
pub mod steamvr;
#[cfg(any(test, feature = "test-support"))]
pub mod testing;
#[cfg(windows)]
pub mod vr;
pub mod vrpath;

use std::net::SocketAddr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use headstart_webcam::broadcast::Sender;

use picture::Pictures;
use screen::{Kept, Log, Screen, State, SteamVr};

/// How often the headset's pose goes out while its screen is up.
const POSE_EVERY: Duration = Duration::from_nanos(1_000_000_000 / 120);
/// How often the games' pictures are looked at while no screen is up.
const LOOK_EVERY: Duration = Duration::from_millis(100);
/// How often [`Headset::wait`] looks whether the thread has ended.
const ENDED_EVERY: Duration = Duration::from_millis(5);

#[derive(Default)]
struct Asked {
    games: Vec<u32>,
    follow: bool,
    recenter: bool,
}

struct Shared {
    asked: Mutex<Asked>,
    state: Mutex<State>,
    stop: AtomicBool,
}

/// The thread that holds SteamVR and the screen in the headset. Stopping or dropping it has the
/// thread take the screen down, leave SteamVR and unload it, and does not wait: SteamVR may not
/// answer. Two threads at once would be one program joined to SteamVR twice, so another is
/// started only once [`Headset::ended`] says this one is done.
pub struct Headset {
    shared: Arc<Shared>,
    target: SocketAddr,
    source: SocketAddr,
    thread: Option<JoinHandle<()>>,
}

impl Headset {
    /// Looks for SteamVR and for a picture from `games`. Poses go to `target` while
    /// [`Headset::follow`] says so. The caller gives the same `kept` to each start, so that a
    /// game keeps its centre from one to the next.
    pub fn start<V, P>(steamvr: V, pictures: P, target: SocketAddr, games: Vec<u32>, kept: Kept, log: Log) -> std::io::Result<Headset>
    where
        V: SteamVr + Send + 'static,
        P: Pictures + Send + 'static,
    {
        let sender = Sender::start(target)?;
        let source = sender.state().local;
        let shared = Arc::new(Shared {
            asked: Mutex::new(Asked { games, ..Asked::default() }),
            state: Mutex::new(State::Waiting),
            stop: AtomicBool::new(false),
        });
        let thread = {
            let shared = shared.clone();
            std::thread::Builder::new().name("headset".into()).spawn(move || run(&shared, Screen::new(steamvr, pictures, kept, log), sender))?
        };
        Ok(Headset { shared, target, source, thread: Some(thread) })
    }

    /// The games whose pictures may be shown.
    pub fn games(&self, games: Vec<u32>) {
        self.shared.asked.lock().unwrap().games = games;
    }

    /// Whether the headset's movement is sent while its screen is up. It is not to begin with.
    pub fn follow(&self, follow: bool) {
        self.shared.asked.lock().unwrap().follow = follow;
    }

    /// Makes where the headset is now the centre, for the screen and the view together. Does
    /// nothing while no screen is up.
    pub fn recenter(&self) {
        self.shared.asked.lock().unwrap().recenter = true;
    }

    pub fn state(&self) -> State {
        self.shared.state.lock().unwrap().clone()
    }

    /// No pose goes out after this, but for one on its way.
    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Release);
        if let Some(t) = &self.thread {
            t.thread().unpark();
        }
    }

    /// The thread is done, and SteamVR left.
    pub fn ended(&mut self) -> bool {
        if self.thread.as_ref().is_some_and(|t| !t.is_finished()) {
            return false;
        }
        if let Some(t) = self.thread.take() {
            t.join().expect("the headset thread panicked");
        }
        true
    }

    /// Waits until it has ended, for as long as `most`. False if it has not by then.
    pub fn wait(&mut self, most: Duration) -> bool {
        let until = Instant::now() + most;
        while !self.ended() {
            if Instant::now() >= until {
                return false;
            }
            std::thread::sleep(ENDED_EVERY);
        }
        true
    }

    /// Where the poses are sent.
    pub fn target(&self) -> SocketAddr {
        self.target
    }

    /// Where the poses leave from, which a receiver sees them come from.
    pub fn source(&self) -> SocketAddr {
        self.source
    }
}

impl Drop for Headset {
    fn drop(&mut self) {
        self.stop();
    }
}

fn run<V: SteamVr, P: Pictures>(shared: &Shared, mut screen: Screen<V, P>, mut sender: Sender) {
    let started = Instant::now();
    let ns = |at: Instant| at.duration_since(started).as_nanos() as i64;
    let mut next = started;
    while !shared.stop.load(Ordering::Acquire) {
        let now = Instant::now();
        let (games, follow, recenter) = {
            let mut asked = shared.asked.lock().unwrap();
            (asked.games.clone(), asked.follow, std::mem::take(&mut asked.recenter))
        };
        screen.look(now, &games, recenter);
        let up = matches!(screen.state(), State::Showing(_));
        {
            let mut state = shared.state.lock().unwrap();
            if *state != *screen.state() {
                *state = screen.state().clone();
            }
        }
        if !up {
            std::thread::park_timeout(LOOK_EVERY);
            next = Instant::now();
            continue;
        }
        let recentred = screen.take_recentred();
        if follow {
            if recentred {
                sender.signal_recenter(ns(now));
            }
            // Told to stop while SteamVR kept it waiting, it sends nothing more.
            if let Some(head) = screen.head().filter(|_| !shared.stop.load(Ordering::Acquire)) {
                sender.send(&head::pose(&head), ns(now));
            }
        }
        next += POSE_EVERY;
        match next.checked_duration_since(Instant::now()) {
            Some(left) => std::thread::sleep(left),
            None => next = Instant::now(),
        }
    }
    screen.close();
}

#[cfg(test)]
mod tests {
    use std::net::UdpSocket;

    use super::*;
    use crate::head::Centre;
    use crate::screen::DISTANCE;
    use crate::testing::{Playing, Running, Seen, LEVEL, TURNED};

    fn until(what: &str, mut done: impl FnMut() -> bool) {
        let end = Instant::now() + Duration::from_secs(10);
        while !done() {
            assert!(Instant::now() < end, "waited ten seconds until {what}");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    #[test]
    fn the_headset_s_movement_goes_out_as_opentrack_while_it_is_followed() {
        let game = UdpSocket::bind("127.0.0.1:0").unwrap();
        game.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
        let seen = Arc::new(Seen::default());
        let target = game.local_addr().unwrap();
        let headset = Headset::start(Running(seen.clone()), Playing(seen.clone()), target, vec![9], Kept::default(), Box::new(|_| {})).unwrap();
        assert_eq!(headset.target(), target);
        until("the screen is up", || headset.state() == State::Showing(9));
        assert_eq!(*seen.placed.lock().unwrap(), Some(Centre::of(&LEVEL).in_front(DISTANCE)));
        *seen.head.lock().unwrap() = TURNED;
        game.set_nonblocking(true).unwrap();
        let mut packet = [0u8; 64];
        assert_eq!(game.recv_from(&mut packet).unwrap_err().kind(), std::io::ErrorKind::WouldBlock, "nothing goes out until the headset is followed");
        game.set_nonblocking(false).unwrap();

        headset.follow(true);
        let (size, from) = game.recv_from(&mut packet).unwrap();
        assert_eq!((size, from), (48, headset.source()));
        let value = |i: usize| f64::from_le_bytes(packet[i * 8..i * 8 + 8].try_into().unwrap());
        let got: [f64; 6] = std::array::from_fn(value);
        for (got, want) in got.iter().zip([10.0, 0.0, 0.0, 90.0, 0.0, 0.0]) {
            assert!((got - want).abs() < 1e-3, "{got} is not {want}");
        }

        headset.recenter();
        until("a packet tells the game of the new centre", || game.recv(&mut packet).unwrap() == 54);
        assert_eq!(&packet[48..52], b"HCAM");
        let yaw = f64::from_le_bytes(packet[24..32].try_into().unwrap());
        assert!(yaw.abs() < 1e-3, "{yaw} from the new centre");
        assert_eq!(*seen.placed.lock().unwrap(), Some(Centre::of(&TURNED).in_front(DISTANCE)));

        assert!(seen.joined.load(Ordering::SeqCst));
        drop(headset);
        until("SteamVR is left", || !seen.joined.load(Ordering::SeqCst));
    }

    #[test]
    fn a_steamvr_that_does_not_answer_is_not_waited_for_and_no_pose_goes_out_once_it_does() {
        let game = UdpSocket::bind("127.0.0.1:0").unwrap();
        game.set_nonblocking(true).unwrap();
        let seen = Arc::new(Seen::default());
        let mut headset = Headset::start(Running(seen.clone()), Playing(seen.clone()), game.local_addr().unwrap(), vec![9], Kept::default(), Box::new(|_| {})).unwrap();
        headset.follow(true);
        let mut packet = [0u8; 64];
        until("a pose arrives", || game.recv(&mut packet).is_ok());
        seen.hang();
        let asked = Instant::now();
        headset.stop();
        assert!(!headset.wait(Duration::from_millis(300)));
        assert!(asked.elapsed() < Duration::from_secs(2), "{:?}", asked.elapsed());
        while game.recv(&mut packet).is_ok() {}
        seen.answer_again();
        assert!(headset.wait(Duration::from_secs(10)) && headset.ended());
        assert!(!seen.joined.load(Ordering::SeqCst));
        assert_eq!(game.recv(&mut packet).unwrap_err().kind(), std::io::ErrorKind::WouldBlock, "the pose it was asked for before it was told to stop");
    }
}
