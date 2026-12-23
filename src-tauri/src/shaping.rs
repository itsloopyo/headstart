// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The webcam's response on other trackers' poses, when the player asks for it: each of player
//! one's poses is shaped as it arrives, so the games, the head at the top of the window and mouse
//! look all get the shaped one. The webcam's own poses come through the same port shaped already,
//! and are told apart by the address they leave from. So are a VR headset's, which are left as they
//! come: its screen moves as the head does, and so must the view on it.
//! What HeadStart sent itself is told from another tracker's here for the headset too, which gives
//! way to one.

use std::net::SocketAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};

use headshot::response::Response;
use headstart_core::opentrack::{Pose, Shape, HEARD_KEPT};
use headstart_webcam::session::Session;
use parking_lot::Mutex;

use crate::settings;
use crate::webcam;

type SourceReader = Box<dyn Fn() -> Option<SocketAddr> + Send + Sync>;

/// How long after a webcam session or the headset ends its last poses can still be waiting in the port.
const DRAIN: Duration = Duration::from_secs(1);

/// Where HeadStart's own poses leave from.
#[derive(Default)]
struct Own {
    /// The webcam session's, once its sender is open.
    webcam: Option<SourceReader>,
    headset: Option<SocketAddr>,
    /// Those that ended, and when, for as long as a receiver remembers a sender.
    ended: Vec<(SocketAddr, Instant)>,
}

impl Own {
    fn end(&mut self, from: SocketAddr) {
        let now = Instant::now();
        self.ended.retain(|(before, at)| *before != from && now.duration_since(*at) < HEARD_KEPT);
        self.ended.push((from, now));
    }

    /// Whether a pose that came from `from` at `at` was one of these. Another program may get an
    /// address after it.
    fn sent(&self, from: SocketAddr, at: Instant) -> bool {
        self.webcam.as_ref().and_then(|source| source()) == Some(from)
            || self.headset == Some(from)
            || self.ended.iter().any(|(before, ended)| *before == from && at < *ended + DRAIN)
    }
}

#[derive(Default)]
pub struct Shaping {
    /// None while other trackers' poses are left as they come.
    response: Mutex<Option<Response>>,
    own: Mutex<Own>,
}

impl Shaping {
    /// Takes the response, and whether it shapes other trackers, from the settings.
    pub fn follow(&self, file: &settings::File) {
        *self.response.lock() = file.tracker_response().then(|| webcam::response(&file.webcam()));
    }

    /// Starts a webcam session and learns to tell its poses. A pose that arrives meanwhile waits,
    /// so none of the session's is taken for another tracker's.
    pub fn starting_webcam(&self, start: impl FnOnce() -> Session) -> Session {
        let mut own = self.own.lock();
        let session = start();
        own.webcam = Some(Box::new(session.source_reader()));
        session
    }

    pub fn webcam_ended(&self) {
        let mut own = self.own.lock();
        if let Some(from) = own.webcam.take().and_then(|source| source()) {
            own.end(from);
        }
    }

    pub fn headset_started(&self, from: SocketAddr) {
        self.own.lock().headset = Some(from);
    }

    pub fn headset_ended(&self, from: SocketAddr) {
        let mut own = self.own.lock();
        own.headset = None;
        own.end(from);
    }

    /// Whether a sender last heard at `at` is HeadStart itself: the webcam or the headset, or one
    /// of theirs that has ended.
    pub fn ours(&self, from: SocketAddr, at: Instant) -> bool {
        self.own.lock().sent(from, at)
    }

    fn shaped(&self, p: &Pose, from: SocketAddr) -> Option<Pose> {
        let response = (*self.response.lock())?;
        if self.ours(from, Instant::now()) {
            return None;
        }
        let [x, y, z, yaw, pitch, roll] = response.apply_packet([p.x, p.y, p.z, p.yaw, p.pitch, p.roll]);
        Some(Pose { x, y, z, yaw, pitch, roll })
    }

    /// For player one's receiver.
    pub fn shape(self: &Arc<Self>) -> Shape {
        let shaping = self.clone();
        Arc::new(move |pose, from| shaping.shaped(pose, from))
    }
}

#[cfg(test)]
mod tests {
    use std::net::UdpSocket;

    use headstart_core::opentrack::Receiver;

    use super::*;

    const TURNED: Pose = Pose { x: 1.0, y: 2.0, z: 3.0, yaw: 10.0, pitch: 20.0, roll: 30.0 };

    fn quick(on: bool) -> settings::File {
        let text = format!("version = 20\n[tracker]\nresponse = {on}\n[webcam.response.yaw]\nsensitivity = 2.0\n");
        toml::from_str(&text).unwrap()
    }

    fn from(port: u16) -> SocketAddr {
        SocketAddr::from(([127, 0, 0, 1], port))
    }

    #[test]
    fn other_trackers_are_shaped_only_while_the_player_asks_and_the_webcams_own_poses_never_twice() {
        let shaping = Shaping::default();
        shaping.follow(&quick(false));
        assert_eq!(shaping.shaped(&TURNED, from(5000)), None);
        shaping.follow(&quick(true));
        shaping.own.lock().webcam = Some(Box::new(|| Some(from(6000))));
        assert_eq!(shaping.shaped(&TURNED, from(5000)), Some(Pose { yaw: 20.0, ..TURNED }));
        assert_eq!(shaping.shaped(&TURNED, from(6000)), None);
        shaping.webcam_ended();
        assert_eq!(shaping.shaped(&TURNED, from(6000)), None, "its last pose may still be in the port");
        shaping.own.lock().ended = vec![(from(6000), Instant::now() - DRAIN)];
        assert_eq!(shaping.shaped(&TURNED, from(6000)), Some(Pose { yaw: 20.0, ..TURNED }));
    }

    #[test]
    fn a_headset_s_poses_are_left_as_they_come_and_another_tracker_s_are_not() {
        let shaping = Shaping::default();
        shaping.follow(&quick(true));
        shaping.headset_started(from(7000));
        assert_eq!(shaping.shaped(&TURNED, from(7000)), None);
        assert_eq!(shaping.shaped(&TURNED, from(5000)), Some(Pose { yaw: 20.0, ..TURNED }));
        shaping.headset_ended(from(7000));
        assert_eq!(shaping.shaped(&TURNED, from(7000)), None, "its last pose may still be in the port");
        shaping.own.lock().ended = vec![(from(7000), Instant::now() - DRAIN)];
        assert_eq!(shaping.shaped(&TURNED, from(7000)), Some(Pose { yaw: 20.0, ..TURNED }));
    }

    #[test]
    fn each_sender_of_headstart_s_own_is_known_for_what_it_sent_after_it_ends_and_nothing_later() {
        let shaping = Shaping::default();
        shaping.own.lock().webcam = Some(Box::new(|| Some(from(6000))));
        shaping.headset_started(from(7000));
        let sent = Instant::now();
        assert!(shaping.ours(from(6000), sent) && shaping.ours(from(7000), sent) && !shaping.ours(from(5000), sent));
        shaping.webcam_ended();
        shaping.own.lock().webcam = Some(Box::new(|| Some(from(6001))));
        shaping.webcam_ended();
        shaping.headset_ended(from(7000));
        for port in [6000, 6001, 7000] {
            assert!(shaping.ours(from(port), sent), "{port}");
            assert!(!shaping.ours(from(port), Instant::now() + 2 * DRAIN), "{port} is somebody else's by then");
        }
    }

    #[test]
    fn a_change_reaches_a_receiver_already_open() {
        let shaping = Arc::new(Shaping::default());
        let rx = Receiver::start_shaped(0, vec![], shaping.shape()).unwrap();
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let sent: Vec<u8> = [1.0f64, 2.0, 3.0, 10.0, 20.0, 30.0].iter().flat_map(|v| v.to_le_bytes()).collect();
        let yaw_after = |packets: u64| {
            sender.send_to(&sent, ("127.0.0.1", rx.state().port)).unwrap();
            let start = Instant::now();
            while rx.state().packets < packets {
                assert!(start.elapsed() < Duration::from_secs(5), "packet {packets} never arrived");
                std::thread::sleep(Duration::from_millis(2));
            }
            rx.latest().unwrap().0.yaw
        };
        assert_eq!(yaw_after(1), 10.0);
        shaping.follow(&quick(true));
        assert_eq!(yaw_after(2), 20.0);
        shaping.follow(&quick(false));
        assert_eq!(yaw_after(3), 10.0);
    }
}
