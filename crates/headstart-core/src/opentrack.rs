// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The OpenTrack UDP protocol: each datagram is 6 little-endian doubles, x y z in
//! centimetres as OpenTrack sends them, then yaw pitch roll in degrees.

use std::collections::VecDeque;
use std::io;
use std::net::{Ipv4Addr, SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use serde::Serialize;

const PACKET_BYTES: usize = 48;
pub const DEFAULT_PORT: u16 = 4242;

/// A pose sample as the tracker sent it.
#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct Pose {
    pub x: f64,
    pub y: f64,
    pub z: f64,
    pub yaw: f64,
    pub pitch: f64,
    pub roll: f64,
}

/// Headcam's trailer after the pose: "HCAM", a version byte, then a recenter counter that
/// moves on each press (cameraunlock-core `OpenTrackPacket`).
const TRAILER_MAGIC: &[u8; 4] = b"HCAM";
const TRAILER_BYTES: usize = 6;
const TRAILER_VERSION: u8 = 1;
/// After this long without packets the last counter is forgotten, so a tracker restarted at
/// counter 0 still counts its first press (core's `kRecenterRearmMs`).
pub const RECENTER_REARM: Duration = Duration::from_secs(5);

/// The recenter counter in a datagram's HCAM trailer, `None` for one without the trailer.
pub fn recenter_counter(buf: &[u8]) -> Option<u8> {
    let t = buf.get(PACKET_BYTES..PACKET_BYTES + TRAILER_BYTES)?;
    (&t[..4] == TRAILER_MAGIC && t[4] >= TRAILER_VERSION).then_some(t[5])
}

/// Counts a tracker's announced recenters by core's rules: the first trailer seen counts, a
/// changed counter counts, and the counter is forgotten after [`RECENTER_REARM`] without
/// packets.
#[derive(Debug, Default, Clone)]
pub struct RecenterCount {
    count: u64,
    counter: Option<u8>,
}

impl RecenterCount {
    /// Takes one packet's trailer counter. `since_last` is the time since the packet before it.
    pub fn take(&mut self, counter: Option<u8>, since_last: Option<Duration>) {
        if since_last.is_some_and(|d| d >= RECENTER_REARM) {
            self.counter = None;
        }
        if let Some(c) = counter {
            if self.counter != Some(c) {
                self.count += 1;
            }
            self.counter = Some(c);
        }
    }

    pub fn count(&self) -> u64 {
        self.count
    }
}

/// The pose in a datagram, or `None` for one too short to be a packet. Longer
/// datagrams carry trailers some trackers append; the first 48 bytes are the pose.
pub fn parse_packet(buf: &[u8]) -> Option<Pose> {
    if buf.len() < PACKET_BYTES {
        return None;
    }
    let f = |i: usize| f64::from_le_bytes(buf[i * 8..i * 8 + 8].try_into().unwrap());
    Some(Pose { x: f(0), y: f(1), z: f(2), yaw: f(3), pitch: f(4), roll: f(5) })
}

/// Puts `pose` in place of the one a datagram holds, and leaves what trails it.
fn write_pose(buf: &mut [u8], p: &Pose) {
    for (i, v) in [p.x, p.y, p.z, p.yaw, p.pitch, p.roll].into_iter().enumerate() {
        buf[i * 8..i * 8 + 8].copy_from_slice(&v.to_le_bytes());
    }
}

/// Changes a pose from a sender before Headstart and the games get it, or None to leave the
/// datagram as it came.
pub type Shape = Arc<dyn Fn(&Pose, SocketAddr) -> Option<Pose> + Send + Sync>;

/// The bounds cameraunlock-core's `OpenTrackPacket` holds every backend's pose to, checked like
/// it on each value narrowed to f32: one full turn, and 100 m of position.
const MAX_ROTATION_DEGREES: f32 = 360.0;
const MAX_POSITION_CM: f32 = 10000.0;

/// Whether a pose is one the backends would take: no NaN, no infinity, and nothing past core's
/// bounds. A finite 1e300 would still turn to NaN in the smoothing filter's f32 quaternion and
/// stay in mouse look's sum of what it has sent.
pub fn within_bounds(p: &Pose) -> bool {
    let within = |v: f64, bound: f32| (v as f32).abs() <= bound;
    [p.yaw, p.pitch, p.roll].iter().all(|&v| within(v, MAX_ROTATION_DEGREES))
        && [p.x, p.y, p.z].iter().all(|&v| within(v, MAX_POSITION_CM))
}

/// How long after the last packet the tracker still counts as live.
pub const LIVE_WINDOW: Duration = Duration::from_secs(1);

#[derive(Debug, Clone, Serialize)]
pub struct ReceiverState {
    pub port: u16,
    pub pose: Option<Pose>,
    pub packets: u64,
    pub live: bool,
    /// The recenters the tracker announced in its HCAM trailer.
    pub recenters: u64,
    /// Datagrams shorter than a packet, dropped.
    pub short_datagrams: u64,
    pub source: Option<String>,
    /// Local ports every datagram is passed on to.
    pub forward_ports: Vec<u16>,
}

/// One packet as it arrived: its pose, when, its number counting from 1, and the
/// recenters announced up to and including it.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Sample {
    pub pose: Pose,
    pub at: Instant,
    pub packet: u64,
    pub recenters: u64,
}

/// How long a sender that has gone quiet is kept for [`Receiver::last_heard_except`].
pub const HEARD_KEPT: Duration = Duration::from_secs(30);

/// Packets kept for [`Receiver::since`], so a reader that looks less often than packets come
/// still sees each one.
const RECENT: usize = 64;

#[derive(Default)]
struct Shared {
    recent: VecDeque<Sample>,
    pose: Option<Pose>,
    at: Option<Instant>,
    packets: u64,
    recenters: RecenterCount,
    short_datagrams: u64,
    source: Option<SocketAddr>,
    /// The last pose [`Shape`] changed: as it came, and as it went on.
    shaped: Option<(Pose, Pose, Instant)>,
    /// The two senders heard from last and when, so one sender can be told from the others.
    heard: Vec<(SocketAddr, Instant)>,
    forward: Vec<u16>,
}

impl Shared {
    /// Takes in one packet that came from `from` just now.
    fn take(&mut self, pose: Pose, recenter: Option<u8>, from: SocketAddr) {
        let now = Instant::now();
        let since_last = self.at.map(|t| now.duration_since(t));
        self.recenters.take(recenter, since_last);
        self.pose = Some(pose);
        self.at = Some(now);
        self.packets += 1;
        let sample = Sample { pose, at: now, packet: self.packets, recenters: self.recenters.count() };
        if self.recent.len() == RECENT {
            self.recent.pop_front();
        }
        self.recent.push_back(sample);
        self.source = Some(from);
        self.heard.retain(|(a, at)| *a != from && now.duration_since(*at) < HEARD_KEPT);
        self.heard.push((from, now));
        // The two latest senders answer `last_heard_except` for any one sender, and a flood from
        // many source ports would otherwise make each packet walk all of them under the lock.
        if self.heard.len() > 2 {
            self.heard.remove(0);
        }
    }
}

/// How long the receive thread waits for a datagram before it looks at its stop flag again.
const READ_TIMEOUT: Duration = Duration::from_millis(200);

/// Listens on a UDP port on every interface, so trackers on the same machine and on
/// the network both reach it. Stops when dropped.
pub struct Receiver {
    port: u16,
    id: u64,
    shared: Arc<Mutex<Shared>>,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

/// Numbers the receivers this process opens, so a reader can tell a receiver opened again
/// on the same port from the one it read before.
static NEXT_ID: AtomicU64 = AtomicU64::new(1);

impl Receiver {
    /// Which receiver this is: no two this process opens share one.
    pub fn id(&self) -> u64 {
        self.id
    }

    /// Binds now, so a port another program holds is an error here, not silence later.
    pub fn start(port: u16, forward: Vec<u16>) -> io::Result<Self> {
        Self::start_reading_for(port, forward, None, READ_TIMEOUT, None)
    }

    /// `start` with each pose going through `shape`, which runs on the receive thread.
    pub fn start_shaped(port: u16, forward: Vec<u16>, shape: Shape) -> io::Result<Self> {
        Self::start_reading_for(port, forward, Some(shape), READ_TIMEOUT, None)
    }

    /// `start` with the receive thread looking at its stop flag on each datagram and after
    /// `read_timeout` without one: a long timeout keeps a stopped receiver from joining until
    /// it is sent a datagram. The channel returned disconnects once the receive thread has ended.
    #[cfg(feature = "test-support")]
    pub fn start_waking_every(
        port: u16,
        forward: Vec<u16>,
        read_timeout: Duration,
    ) -> io::Result<(Self, std::sync::mpsc::Receiver<()>)> {
        let (ended, ending) = std::sync::mpsc::channel();
        Ok((Self::start_reading_for(port, forward, None, read_timeout, Some(ended))?, ending))
    }

    fn start_reading_for(
        port: u16,
        forward: Vec<u16>,
        shape: Option<Shape>,
        read_timeout: Duration,
        ended: Option<std::sync::mpsc::Sender<()>>,
    ) -> io::Result<Self> {
        let socket = UdpSocket::bind(("0.0.0.0", port))?;
        // Port 0 is whichever the system gives.
        let port = socket.local_addr()?.port();
        socket.set_read_timeout(Some(read_timeout))?;
        let relay = UdpSocket::bind(("127.0.0.1", 0))?;
        let shared = Arc::new(Mutex::new(Shared { forward, ..Shared::default() }));
        let stop = Arc::new(AtomicBool::new(false));
        let thread = {
            let shared = shared.clone();
            let stop = stop.clone();
            std::thread::Builder::new()
                .name(format!("opentrack-{port}"))
                .spawn(move || {
                    receive(port, &socket, &relay, &shared, shape.as_ref(), &stop);
                    drop(ended);
                })?
        };
        Ok(Self { port, id: NEXT_ID.fetch_add(1, Ordering::Relaxed), shared, stop, thread: Some(thread) })
    }

    /// Tells the receive thread to stop without waiting for it, so several can wind down at
    /// once before they are dropped: each wakes within its read timeout (200 ms from `start`).
    pub fn stop_soon(&self) {
        self.stop.store(true, Ordering::Relaxed);
    }

    pub fn set_forward(&self, forward: Vec<u16>) {
        self.shared.lock().unwrap().forward = forward;
    }

    /// The latest pose, when it arrived, and how many packets had come by then.
    pub fn latest(&self) -> Option<(Pose, Instant, u64)> {
        let s = self.shared.lock().unwrap();
        Some((s.pose?, s.at?, s.packets))
    }

    /// The last pose [`Shape`] changed, as it came and as it went on, while the tracker is live.
    pub fn shaped(&self) -> Option<(Pose, Pose)> {
        let s = self.shared.lock().unwrap();
        s.shaped.filter(|(_, _, at)| at.elapsed() < LIVE_WINDOW).map(|(came, went, _)| (came, went))
    }

    /// The packets after packet number `after`, oldest first: at most the last 64, so a reader
    /// that fell further behind starts from those.
    pub fn since(&self, after: u64) -> Vec<Sample> {
        self.shared.lock().unwrap().recent.iter().filter(|s| s.packet > after).copied().collect()
    }

    /// When a packet last came from a sender that is not one of `ours`, which is asked of each
    /// sender with when it was last heard. A sender is forgotten once it has been quiet for
    /// [`HEARD_KEPT`] when the next packet from anyone arrives, or once two other senders have
    /// been heard since.
    pub fn last_heard_except(&self, ours: impl Fn(SocketAddr, Instant) -> bool) -> Option<Instant> {
        let s = self.shared.lock().unwrap();
        s.heard.iter().filter(|(from, at)| !ours(*from, *at)).map(|(_, at)| *at).max()
    }

    /// The recenters the tracker has announced so far. One that moves starts a filter fresh.
    pub fn recenters(&self) -> u64 {
        self.shared.lock().unwrap().recenters.count()
    }

    pub fn state(&self) -> ReceiverState {
        let s = self.shared.lock().unwrap();
        ReceiverState {
            port: self.port,
            pose: s.pose,
            packets: s.packets,
            live: s.at.is_some_and(|t| t.elapsed() < LIVE_WINDOW),
            recenters: s.recenters.count(),
            short_datagrams: s.short_datagrams,
            source: s.source.map(|a| a.to_string()),
            forward_ports: s.forward.clone(),
        }
    }
}

/// The receive thread: takes each datagram on `socket` into `shared` and passes it on through
/// `relay`, its pose changed by `shape`, until `stop` is set.
fn receive(port: u16, socket: &UdpSocket, relay: &UdpSocket, shared: &Mutex<Shared>, shape: Option<&Shape>, stop: &AtomicBool) {
    // Room for the largest datagram UDP carries: Windows fails a read into a smaller buffer with
    // WSAEMSGSIZE, which anyone on the network could send to stop the receiver.
    let mut buf = vec![0u8; 1 << 16];
    let mut forward: Vec<u16> = Vec::new();
    loop {
        let read = socket.recv_from(&mut buf);
        // Looked at after the read, never before it: a receiver told to stop before its thread
        // first ran still ends from a read, on a datagram or the read timeout, like any other.
        if stop.load(Ordering::Relaxed) {
            return;
        }
        let (n, from) = match read {
            Ok(r) => r,
            Err(e) if matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut) => continue,
            // A datagram bounced by an earlier send (WSAECONNRESET on Windows)
            // says nothing about this socket.
            Err(e) if e.kind() == io::ErrorKind::ConnectionReset => continue,
            Err(e) => panic!("OpenTrack receive on port {port} failed: {e}"),
        };
        let Some(pose) = parse_packet(&buf[..n]) else {
            shared.lock().unwrap().short_datagrams += 1;
            continue;
        };
        let recenter = recenter_counter(&buf[..n]);
        // A tracker can put anything in its six doubles. Headstart takes no pose the backends
        // would refuse; the games still get the datagram and judge it themselves.
        let usable = within_bounds(&pose);
        let shaped = shape.filter(|_| usable).and_then(|shape| shape(&pose, from));
        if let Some(shaped) = &shaped {
            write_pose(&mut buf[..n], shaped);
        }
        {
            let mut shared = shared.lock().unwrap();
            if usable {
                shared.take(shaped.unwrap_or(pose), recenter, from);
                shared.shaped = shaped.map(|went| (pose, went, Instant::now()));
            }
            forward.clear();
            forward.extend_from_slice(&shared.forward);
        }
        for &to in &forward {
            // A game that has closed leaves nothing listening; the send is still fine to drop.
            let _ = relay.send_to(&buf[..n], (Ipv4Addr::LOCALHOST, to));
        }
    }
}

impl Drop for Receiver {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(t) = self.thread.take() {
            t.join().expect("the OpenTrack receive thread panicked");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn packet(v: [f64; 6]) -> Vec<u8> {
        v.iter().flat_map(|d| d.to_le_bytes()).collect()
    }

    #[test]
    fn parses_all_six_axes_in_opentrack_order() {
        let p = parse_packet(&packet([1.0, 2.0, 3.0, 10.0, 20.0, 30.0])).unwrap();
        assert_eq!(p, Pose { x: 1.0, y: 2.0, z: 3.0, yaw: 10.0, pitch: 20.0, roll: 30.0 });
    }

    /// A shaped receiver, the socket its datagrams go on to, and one that sends to it.
    fn shaped_by(shape: Shape) -> (Receiver, UdpSocket, UdpSocket) {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let rx = Receiver::start_shaped(0, vec![target.local_addr().unwrap().port()], shape).unwrap();
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        sender.connect(("127.0.0.1", rx.port)).unwrap();
        (rx, target, sender)
    }

    #[test]
    fn a_shaped_pose_goes_to_headstart_and_the_games_with_the_recenter_trailer_kept() {
        let (rx, target, sender) = shaped_by(Arc::new(|p, _| Some(Pose { yaw: p.yaw * 2.0, ..*p })));
        let mut sent = packet([1.0, 2.0, 3.0, 10.0, 20.0, 30.0]);
        sent.extend_from_slice(b"HCAM\x01\x07");
        sender.send(&sent).unwrap();
        let mut buf = [0u8; 128];
        let n = target.recv(&mut buf).unwrap();
        let mut wanted = packet([1.0, 2.0, 3.0, 20.0, 20.0, 30.0]);
        wanted.extend_from_slice(b"HCAM\x01\x07");
        assert_eq!(&buf[..n], &wanted[..]);
        assert_eq!(rx.latest().unwrap().0.yaw, 20.0);
        assert_eq!(rx.recenters(), 1);
        let (came, went) = rx.shaped().unwrap();
        assert_eq!((came.yaw, went.yaw), (10.0, 20.0));
        std::thread::sleep(LIVE_WINDOW);
        assert_eq!(rx.shaped(), None, "a tracker gone quiet is still shown");
    }

    #[test]
    fn a_pose_left_alone_or_out_of_bounds_goes_on_byte_for_byte() {
        let (rx, target, sender) = shaped_by(Arc::new(|p, _| (p.yaw > 100.0).then(|| Pose { yaw: 0.0, ..*p })));
        // (A sixth value whose bits a copy through a Pose must not change, and a byte that trails it.)
        let mut alone = packet([1.0, 2.0, 3.0, 10.0, 20.0, -0.0]);
        alone.push(9);
        let past = packet([1.0, 2.0, 3.0, 400.0, 20.0, f64::NAN]);
        let mut buf = [0u8; 128];
        for sent in [alone, past] {
            sender.send(&sent).unwrap();
            let n = target.recv(&mut buf).unwrap();
            assert_eq!(&buf[..n], &sent[..]);
        }
        assert_eq!(rx.shaped(), None);
    }

    #[test]
    fn rejects_a_short_buffer() {
        assert!(parse_packet(&[0u8; 47]).is_none());
    }

    #[test]
    fn accepts_the_exact_length_and_ignores_trailers() {
        assert!(parse_packet(&[0u8; PACKET_BYTES]).is_some());
        let mut long = packet([0.0, 0.0, 0.0, 5.0, 0.0, 0.0]);
        long.extend_from_slice(b"HCAM trailer");
        assert_eq!(parse_packet(&long).unwrap().yaw, 5.0);
    }

    #[test]
    fn receives_and_forwards_over_loopback() {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let forward = target.local_addr().unwrap().port();
        let rx = Receiver::start(0, vec![forward]).unwrap();
        let port = rx.port;
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let sent = packet([0.5, 0.0, 0.0, 12.0, -3.0, 1.0]);
        sender.send_to(&sent, ("127.0.0.1", port)).unwrap();
        let mut buf = [0u8; 64];
        let (n, _) = target.recv_from(&mut buf).unwrap();
        assert_eq!(&buf[..n], &sent[..]);
        let state = rx.state();
        assert_eq!(state.packets, 1);
        assert!(state.live);
        assert_eq!(state.pose.unwrap().yaw, 12.0);
    }

    #[test]
    fn a_pose_that_is_not_a_number_is_passed_on_but_never_becomes_the_trackers_pose() {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let rx = Receiver::start(0, vec![target.local_addr().unwrap().port()]).unwrap();
        let port = rx.port;
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let bad = packet([0.0, 0.0, 0.0, f64::INFINITY, f64::NAN, 0.0]);
        sender.send_to(&bad, ("127.0.0.1", port)).unwrap();
        let mut buf = [0u8; 64];
        let (n, _) = target.recv_from(&mut buf).unwrap();
        assert_eq!(&buf[..n], &bad[..]);
        sender.send_to(&packet([0.0, 0.0, 0.0, 7.0, 0.0, 0.0]), ("127.0.0.1", port)).unwrap();
        target.recv_from(&mut buf).unwrap();
        let state = rx.state();
        assert_eq!((state.packets, state.pose.unwrap().yaw), (1, 7.0));
        assert_eq!(rx.since(0).len(), 1);
    }

    #[test]
    fn a_pose_past_core_s_bounds_is_passed_on_but_never_becomes_the_trackers_pose() {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let rx = Receiver::start(0, vec![target.local_addr().unwrap().port()]).unwrap();
        let port = rx.port;
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let huge = packet([0.0, 0.0, 0.0, 1e300, 0.0, 0.0]);
        sender.send_to(&huge, ("127.0.0.1", port)).unwrap();
        let mut buf = [0u8; 64];
        let (n, _) = target.recv_from(&mut buf).unwrap();
        assert_eq!(&buf[..n], &huge[..]);
        sender.send_to(&packet([0.0, 0.0, 0.0, 7.0, 0.0, 0.0]), ("127.0.0.1", port)).unwrap();
        target.recv_from(&mut buf).unwrap();
        let state = rx.state();
        assert_eq!((state.packets, state.pose.unwrap().yaw), (1, 7.0));
    }

    #[test]
    fn the_bounds_are_core_s_one_turn_and_100_metres() {
        let pose = |v: [f64; 6]| Pose { x: v[0], y: v[1], z: v[2], yaw: v[3], pitch: v[4], roll: v[5] };
        assert!(within_bounds(&pose([10000.0, -10000.0, 0.0, 360.0, -360.0, 180.0])));
        for bad in [
            [0.0, 0.0, 0.0, 360.1, 0.0, 0.0],
            [0.0, 0.0, 0.0, 0.0, -1e300, 0.0],
            [0.0, 0.0, 0.0, 0.0, 0.0, f64::NAN],
            [10000.5, 0.0, 0.0, 0.0, 0.0, 0.0],
            [0.0, -1.7e308, 0.0, 0.0, 0.0, 0.0],
            [0.0, 0.0, f64::INFINITY, 0.0, 0.0, 0.0],
        ] {
            assert!(!within_bounds(&pose(bad)), "{bad:?}");
        }
    }

    #[test]
    fn tells_one_sender_from_the_others() {
        let rx = Receiver::start(0, Vec::new()).unwrap();
        let port = rx.port;
        let ours = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let theirs = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let wait_for = |packets: u64| {
            let deadline = Instant::now() + Duration::from_secs(2);
            while rx.state().packets < packets {
                assert!(Instant::now() < deadline, "the receiver took no packet {packets}");
                std::thread::sleep(Duration::from_millis(5));
            }
        };
        let addr = ours.local_addr().unwrap();
        let ours_addr = |from: SocketAddr, _: Instant| from == addr;
        let nobody = |_: SocketAddr, _: Instant| false;
        assert_eq!(rx.last_heard_except(nobody), None);
        ours.send_to(&packet([0.0; 6]), ("127.0.0.1", port)).unwrap();
        wait_for(1);
        assert_eq!(rx.last_heard_except(ours_addr), None, "only our own sender has sent");
        assert!(rx.last_heard_except(nobody).is_some());
        theirs.send_to(&packet([0.0; 6]), ("127.0.0.1", port)).unwrap();
        wait_for(2);
        let heard = rx.last_heard_except(ours_addr).expect("another sender was heard");
        assert!(heard.elapsed() < Duration::from_secs(1));
        ours.send_to(&packet([0.0; 6]), ("127.0.0.1", port)).unwrap();
        wait_for(3);
        assert_eq!(rx.last_heard_except(ours_addr), Some(heard), "our own packet is not another sender's");
        assert_eq!(rx.last_heard_except(|_, at| at <= heard), rx.last_heard_except(nobody), "each sender is told with its own time");
    }

    fn trailer(counter: u8) -> Vec<u8> {
        let mut p = packet([0.0; 6]);
        p.extend_from_slice(b"HCAM");
        p.extend_from_slice(&[1, counter]);
        p
    }

    #[test]
    fn reads_the_recenter_counter_from_the_hcam_trailer_only() {
        assert_eq!(recenter_counter(&trailer(7)), Some(7));
        assert_eq!(recenter_counter(&packet([0.0; 6])), None);
        let mut other = packet([0.0; 6]);
        other.extend_from_slice(&[1, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(recenter_counter(&other), None, "OpenTrack's 56-byte frame number is not a trailer");
        let mut old = trailer(3);
        old[52] = 0;
        assert_eq!(recenter_counter(&old), None, "a version below 1 is not read");
    }

    #[test]
    fn a_first_trailer_a_changed_counter_and_one_after_silence_each_count_once() {
        let mut c = RecenterCount::default();
        let tick = Some(Duration::from_millis(16));
        c.take(None, None);
        assert_eq!(c.count(), 0);
        c.take(Some(4), tick);
        assert_eq!(c.count(), 1, "the first trailer seen counts");
        c.take(Some(4), tick);
        assert_eq!(c.count(), 1, "the same counter again does not");
        c.take(None, tick);
        c.take(Some(5), tick);
        assert_eq!(c.count(), 2, "a changed counter counts");
        c.take(Some(5), Some(RECENTER_REARM - Duration::from_millis(1)));
        assert_eq!(c.count(), 2);
        c.take(Some(5), Some(RECENTER_REARM));
        assert_eq!(c.count(), 3, "after five seconds without packets the counter is new again");
    }

    #[test]
    fn relays_byte_for_byte_and_counts_recenters_and_short_datagrams() {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let forward = target.local_addr().unwrap().port();
        let rx = Receiver::start(0, vec![forward]).unwrap();
        let port = rx.port;
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let mut buf = [0u8; 128];
        let mut long = packet([0.0, 0.0, 0.0, 1.0, 2.0, 3.0]);
        long.extend_from_slice(&9u64.to_le_bytes());
        for sent in [trailer(0), long, trailer(1)] {
            sender.send_to(&sent, ("127.0.0.1", port)).unwrap();
            let (n, _) = target.recv_from(&mut buf).unwrap();
            assert_eq!(&buf[..n], &sent[..], "a {}-byte packet goes on unchanged", sent.len());
        }
        sender.send_to(&[0u8; 30], ("127.0.0.1", port)).unwrap();
        sender.send_to(&trailer(1), ("127.0.0.1", port)).unwrap();
        let (n, _) = target.recv_from(&mut buf).unwrap();
        assert_eq!(n, 54, "the 30-byte datagram was not relayed");
        let state = rx.state();
        assert_eq!((state.packets, state.short_datagrams, state.recenters), (4, 1, 2));
        assert_eq!(rx.recenters(), 2);
        let since: Vec<(u64, u64)> = rx.since(1).iter().map(|s| (s.packet, s.recenters)).collect();
        assert_eq!(since, vec![(2, 1), (3, 2), (4, 2)]);
        assert!(rx.since(4).is_empty());
    }

    #[test]
    fn a_datagram_of_the_largest_size_udp_carries_is_relayed_and_the_receiver_keeps_going() {
        let target = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        target.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        let rx = Receiver::start(0, vec![target.local_addr().unwrap().port()]).unwrap();
        let port = rx.port;
        let sender = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let mut huge = packet([0.0, 0.0, 0.0, 3.0, 0.0, 0.0]);
        huge.resize(65_507, 0xAB);
        sender.send_to(&huge, ("127.0.0.1", port)).unwrap();
        let mut buf = vec![0u8; 1 << 16];
        let (n, _) = target.recv_from(&mut buf).unwrap();
        assert_eq!(&buf[..n], &huge[..], "the whole datagram goes on");
        sender.send_to(&packet([0.0, 0.0, 0.0, 9.0, 0.0, 0.0]), ("127.0.0.1", port)).unwrap();
        target.recv_from(&mut buf).unwrap();
        let state = rx.state();
        assert_eq!((state.packets, state.pose.unwrap().yaw), (2, 9.0));
    }

    #[test]
    fn many_senders_keep_only_the_two_latest_and_still_tell_one_from_the_others() {
        let mut s = Shared::default();
        let pose = Pose { x: 0.0, y: 0.0, z: 0.0, yaw: 0.0, pitch: 0.0, roll: 0.0 };
        let addr = |p: u16| SocketAddr::from((Ipv4Addr::LOCALHOST, p));
        for p in 1..=1000 {
            s.take(pose, None, addr(p));
        }
        assert_eq!(s.heard.iter().map(|(a, _)| a.port()).collect::<Vec<_>>(), vec![999, 1000]);
        s.take(pose, None, addr(999));
        assert_eq!(s.heard.iter().map(|(a, _)| a.port()).collect::<Vec<_>>(), vec![1000, 999]);
    }

    #[test]
    fn a_port_already_taken_is_an_error() {
        let held = UdpSocket::bind(("0.0.0.0", 0)).unwrap();
        let port = held.local_addr().unwrap().port();
        assert!(Receiver::start(port, Vec::new()).is_err());
    }
}
