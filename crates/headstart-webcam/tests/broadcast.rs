// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::net::UdpSocket;
use std::time::Duration;

use headstart_webcam::broadcast::{recenter_burst_packets, Sender, PACKET_SIZE, PACKET_SIZE_WITH_TRAILER};
use headshot::pose::Pose;

fn pair() -> (UdpSocket, Sender) {
    let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
    receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
    let sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
    (receiver, sender)
}

const MS: i64 = 1_000_000;

fn values(d: &[u8]) -> [f64; 6] {
    std::array::from_fn(|i| f64::from_le_bytes(d[i * 8..i * 8 + 8].try_into().unwrap()))
}

#[test]
fn a_pose_goes_out_at_once_exactly_as_given() {
    let (receiver, mut sender) = pair();
    let mut buf = [0u8; 256];
    for step in 0..3i64 {
        let p = Pose { x: 2.0, y: -3.0, z: 5.0 + step as f64, yaw: 30.0, pitch: -10.0, roll: 4.0, ..Pose::ZERO };
        sender.send(&p, step * 33 * MS);
        let (n, from) = receiver.recv_from(&mut buf).unwrap();
        assert_eq!(n, PACKET_SIZE);
        assert_eq!(from, sender.state().local, "the receiver sees the pose come from another address than the sender reports");
        assert_eq!(values(&buf), [2.0, -3.0, 5.0 + step as f64, 30.0, -10.0, 4.0]);
    }
    receiver.set_nonblocking(true).unwrap();
    assert!(receiver.recv(&mut buf).is_err(), "a pose went out more than once");
}

#[test]
fn the_pose_rate_is_measured_from_the_sends() {
    let (_receiver, mut sender) = pair();
    assert_eq!(sender.pose_rate_hz(), 0.0);
    sender.send(&Pose::ZERO, 0);
    assert_eq!(sender.pose_rate_hz(), 0.0, "one send is no rate");
    let mut state = sender.state();
    for i in 1..=10 {
        sender.send(&Pose::ZERO, i * 50 * MS);
    }
    let rate = sender.pose_rate_hz();
    assert!((rate - 20.0).abs() < 1e-6, "50 ms apart measured {rate} Hz");
    assert_eq!(sender.state().pose_rate_hz, rate);
    sender.refresh(&mut state);
    assert_eq!(state.pose_rate_hz, rate, "a refreshed state kept the rate from before the sends");
}

#[test]
fn a_recenter_with_no_rate_yet_still_announces_itself() {
    let (receiver, mut sender) = pair();
    let mut buf = [0u8; 256];
    sender.signal_recenter(0);
    let burst = recenter_burst_packets(0) as i64;
    for i in 0..burst {
        sender.send(&Pose::ZERO, i * 33 * MS);
        assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE_WITH_TRAILER);
        assert_eq!(&buf[48..52], b"HCAM");
    }
    sender.send(&Pose::ZERO, burst * 33 * MS);
    assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE);
}

#[test]
fn a_lost_head_neither_slows_the_rate_nor_carries_a_burst_to_the_next_lock() {
    let (receiver, mut sender) = pair();
    let mut buf = [0u8; 256];
    for i in 0..5 {
        sender.send(&Pose::ZERO, i * 33 * MS);
        receiver.recv(&mut buf).unwrap();
    }
    sender.signal_recenter(5 * 33 * MS);
    sender.send(&Pose::ZERO, 5 * 33 * MS);
    assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE_WITH_TRAILER);
    let before = sender.pose_rate_hz();
    sender.send(&Pose::ZERO, 5 * 33 * MS + 700 * MS);
    assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE, "the head found again after 0.7 s got the old burst's trailer");
    assert_eq!(sender.pose_rate_hz(), before, "the gap pulled the rate from {before} to {}", sender.pose_rate_hz());
}

#[test]
fn a_recenter_on_the_head_found_again_still_announces_itself() {
    let (receiver, mut sender) = pair();
    let mut buf = [0u8; 256];
    for i in 0..5 {
        sender.send(&Pose::ZERO, i * 33 * MS);
        receiver.recv(&mut buf).unwrap();
    }
    let found_again = 4 * 33 * MS + 700 * MS;
    sender.signal_recenter(found_again);
    sender.send(&Pose::ZERO, found_again);
    assert_eq!(receiver.recv(&mut buf).unwrap(), PACKET_SIZE_WITH_TRAILER, "the gap before the recenter ended the recenter's own burst");
    assert_eq!(&buf[48..52], b"HCAM");
}
