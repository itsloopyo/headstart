// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Sends each processed webcam pose over OpenTrack UDP the moment it is made. A recenter
//! is announced with the Headcam trailer for half a second.
//!
//! A pose goes out once, when it exists. Resending the latest pose on a timer of its own
//! made the game see new poses at 17, 33 or 50 ms gaps off a 30 Hz camera, wherever the
//! tracker's finish fell against the timer, and its interpolator, which spaces poses
//! evenly, turned a slow pan into a camera that kept speeding up and slowing down.

use std::io;
use std::net::{SocketAddr, UdpSocket};

use headshot::pose::Pose;

pub const PACKET_SIZE: usize = 48;
pub const PACKET_SIZE_WITH_TRAILER: usize = 54;
/// A Wi-Fi loss burst runs 50-200 ms whatever the rate, so the burst is sized in time.
const RECENTER_BURST_SECONDS: f64 = 0.5;
const RECENTER_BURST_MIN_PACKETS: u32 = 5;
const TRAILER_MAGIC: &[u8; 4] = b"HCAM";
const TRAILER_VERSION: u8 = 1;

const SEND_EMA: f64 = 0.2;
/// A longer gap is a lost head, not the pose rate, and ends a recenter burst still running:
/// left over, it would announce a recenter on the head found again.
const LOST_GAP_SECONDS: f64 = RECENTER_BURST_SECONDS;

pub fn recenter_burst_packets(rate_hz: u32) -> u32 {
    RECENTER_BURST_MIN_PACKETS.max((RECENTER_BURST_SECONDS * rate_hz as f64).ceil() as u32)
}

/// The OpenTrack packet: six little-endian doubles, x y z in centimetres and yaw pitch roll
/// in degrees. Plain OpenTrack on Windows rejects datagrams over 48 bytes, so the trailer
/// rides only the burst after a recenter.
#[derive(Default)]
pub struct Encoder {
    recenter_counter: u8,
    trailer_packets_left: u32,
}

impl Encoder {
    pub fn signal_recenter(&mut self, rate_hz: u32) {
        self.recenter_counter = self.recenter_counter.wrapping_add(1);
        self.trailer_packets_left = recenter_burst_packets(rate_hz);
    }

    pub fn end_burst(&mut self) {
        self.trailer_packets_left = 0;
    }

    pub fn encode(&mut self, v: [f64; 6], out: &mut [u8; PACKET_SIZE_WITH_TRAILER]) -> usize {
        for (i, x) in v.iter().enumerate() {
            out[i * 8..i * 8 + 8].copy_from_slice(&x.to_le_bytes());
        }
        if self.trailer_packets_left == 0 {
            return PACKET_SIZE;
        }
        self.trailer_packets_left -= 1;
        out[48..52].copy_from_slice(TRAILER_MAGIC);
        out[52] = TRAILER_VERSION;
        out[53] = self.recenter_counter;
        PACKET_SIZE_WITH_TRAILER
    }
}

fn seconds(ns: i64) -> f64 {
    ns as f64 * 1e-9
}

fn pose_values(p: &Pose) -> [f64; 6] {
    [p.x, p.y, p.z, p.yaw, p.pitch, p.roll]
}

/// What the sender has done, for the window.
#[derive(Debug, Clone, serde::Serialize)]
pub struct SenderState {
    pub target: String,
    /// The address the poses leave from, which a receiver sees them come from.
    pub local: SocketAddr,
    pub pose_rate_hz: f64,
    pub send_failures: u64,
    pub last_error: Option<String>,
}

/// Sends to one UDP target. A lost head sends nothing, and the receiver holds its last
/// pose.
pub struct Sender {
    socket: UdpSocket,
    target: SocketAddr,
    local: SocketAddr,
    encoder: Encoder,
    buf: [u8; PACKET_SIZE_WITH_TRAILER],
    last_send_ns: Option<i64>,
    send_interval: Option<f64>,
    send_failures: u64,
    last_error: Option<String>,
}

impl Sender {
    pub fn start(target: SocketAddr) -> io::Result<Sender> {
        // Bound to the loopback address for a target on this PC, so the address a receiver
        // sees is the one this socket reports.
        let ip = if target.ip().is_loopback() {
            target.ip()
        } else if target.is_ipv4() {
            std::net::Ipv4Addr::UNSPECIFIED.into()
        } else {
            std::net::Ipv6Addr::UNSPECIFIED.into()
        };
        let socket = UdpSocket::bind((ip, 0))?;
        socket.connect(target)?;
        let local = socket.local_addr()?;
        Ok(Sender {
            socket,
            target,
            local,
            encoder: Encoder::default(),
            buf: [0; PACKET_SIZE_WITH_TRAILER],
            last_send_ns: None,
            send_interval: None,
            send_failures: 0,
            last_error: None,
        })
    }

    /// Sends `pose` at `now_ns`, the caller's monotonic clock in nanoseconds, which every
    /// send and recenter of this sender is timed on.
    pub fn send(&mut self, pose: &Pose, now_ns: i64) {
        if let Some(last) = self.last_send_ns {
            let dt = seconds(now_ns - last);
            if dt > LOST_GAP_SECONDS {
                self.encoder.end_burst();
            } else {
                self.send_interval = Some(self.send_interval.map_or(dt, |old| SEND_EMA * dt + (1.0 - SEND_EMA) * old));
            }
        }
        self.last_send_ns = Some(now_ns);
        let n = self.encoder.encode(pose_values(pose), &mut self.buf);
        match self.socket.send(&self.buf[..n]) {
            Ok(_) => {
                self.send_failures = 0;
                self.last_error = None;
            }
            Err(e) => {
                self.send_failures += 1;
                self.last_error = Some(e.to_string());
            }
        }
    }

    /// Poses a second, measured over the recent sends.
    pub fn pose_rate_hz(&self) -> f64 {
        self.send_interval.map_or(0.0, |dt| if dt > 0.0 { 1.0 / dt } else { 0.0 })
    }

    /// The next half second of sends carries the trailer, at the rate poses are going out.
    /// Made at `now_ns`, on the clock [`Sender::send`] is given.
    pub fn signal_recenter(&mut self, now_ns: i64) {
        // A send still to come after a lost head must not take this burst for one left over.
        if self.last_send_ns.is_some_and(|last| seconds(now_ns - last) > LOST_GAP_SECONDS) {
            self.last_send_ns = None;
        }
        let rate = self.pose_rate_hz().round() as u32;
        self.encoder.signal_recenter(rate);
    }

    pub fn state(&self) -> SenderState {
        SenderState {
            target: self.target.to_string(),
            local: self.local,
            pose_rate_hz: self.pose_rate_hz(),
            send_failures: self.send_failures,
            last_error: self.last_error.clone(),
        }
    }

    /// Brings `state`, made by [`Sender::state`], up to date without remaking its target.
    pub fn refresh(&self, state: &mut SenderState) {
        state.pose_rate_hz = self.pose_rate_hz();
        state.send_failures = self.send_failures;
        state.last_error.clone_from(&self.last_error);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_send_that_gets_through_clears_the_error_of_the_one_that_failed() {
        let receiver = UdpSocket::bind("127.0.0.1:0").unwrap();
        let mut sender = Sender::start(receiver.local_addr().unwrap()).unwrap();
        sender.send_failures = 1;
        sender.last_error = Some("the send before failed".into());
        sender.send(&Pose::ZERO, 0);
        let state = sender.state();
        assert_eq!((state.send_failures, state.last_error), (0, None));
    }
}
