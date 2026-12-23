// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Smoothing for trackers other than Headstart's webcam. Each game's backend runs Accela on the
//! players its file lists, after its jump gate; Headstart writes that list and the amount into
//! every game it has on. Headstart's own view of the pose, for the head view and mouse look,
//! runs the same filter here per player, so it shows what the games get.

use std::time::Instant;

use headshot::pose::Pose as FilterPose;
use headshot::quat::from_euler_yxz;
use headshot::smoothing::{Engine, Smoother, SmoothingParams};
use headstart_core::opentrack::{Pose, Receiver, Sample, RECENTER_REARM};
use headstart_core::prefs::game::BackendSmoothing;

use crate::settings::File;
use crate::tracker::PLAYERS;

/// What each game's backend is told: the players whose tracker it smooths and how much.
/// The players HeadStart's `own` trackers send to are left out: the webcam's pose is smoothed
/// already, and a headset's needs none.
pub fn for_backends(file: &File, own: [Option<u8>; 2]) -> BackendSmoothing {
    let s = file.tracker_smoothing();
    let players = s.players.into_iter().filter(|&p| !own.contains(&Some(p))).collect();
    BackendSmoothing { amount: s.amount as f32, players }
}

/// One player's pose as Headstart shows and turns it: filtered once per packet while the
/// player's switch is on, as the backend filters it, and as it arrived while off.
pub struct PlayerFilter {
    smoother: Option<Smoother>,
    amount: f64,
    /// The last packet taken, and the recenter count and arrival time it came with.
    last: Option<Sample>,
    out: Option<FilterPose>,
    /// The arrival of the first packet taken, from which the filter's clock runs.
    epoch: Option<Instant>,
    /// The receiver the packets were taken from (`Receiver::id`).
    receiver: Option<u64>,
}

impl Default for PlayerFilter {
    fn default() -> Self {
        PlayerFilter { smoother: None, amount: 0.0, last: None, out: None, epoch: None, receiver: None }
    }
}

fn to_filter(p: &Pose) -> FilterPose {
    FilterPose { x: p.x, y: p.y, z: p.z, yaw: p.yaw, pitch: p.pitch, roll: p.roll, quat: from_euler_yxz(p.yaw, p.pitch, p.roll), capture_ns: 0 }
}

impl PlayerFilter {
    /// Takes the packets that came since the last call, oldest first, and gives the newest
    /// with the pose to show in place of its own. Off, it gives the newest as it came.
    pub fn take(&mut self, samples: &[Sample], on: bool, amount: f64) -> Option<Sample> {
        if !on {
            self.smoother = None;
            self.out = None;
            if let Some(s) = samples.last() {
                self.last = Some(*s);
            }
            return self.last;
        }
        let params = SmoothingParams::from_knob(amount);
        if amount != self.amount {
            if let Some(f) = &mut self.smoother {
                f.set(&params);
            }
            self.amount = amount;
        }
        // Switched on with no packet since: the filter starts from the last one taken.
        let resumed;
        let samples = if self.smoother.is_none() && samples.is_empty() {
            resumed = self.last;
            resumed.as_slice()
        } else {
            samples
        };
        for s in samples {
            let fresh = match (&self.smoother, &self.last) {
                (None, _) | (_, None) => true,
                (Some(_), Some(last)) => s.recenters != last.recenters || s.at.duration_since(last.at) >= RECENTER_REARM,
            };
            if fresh {
                self.smoother = Some(Smoother::new(&params));
            }
            // Accela takes 0 as "no sample yet", so the clock starts at 1 s.
            let epoch = *self.epoch.get_or_insert(s.at);
            let time = 1.0 + s.at.saturating_duration_since(epoch).as_secs_f64();
            let filter = self.smoother.as_mut().expect("a filter was made above");
            self.out = Some(filter.filter(&to_filter(&s.pose), time, Engine::Accela));
            self.last = Some(*s);
        }
        let (out, last) = (self.out?, self.last?);
        let pose = Pose { x: out.x, y: out.y, z: out.z, yaw: out.yaw, pitch: out.pitch, roll: out.roll };
        Some(Sample { pose, ..last })
    }

    /// Takes what `receiver` has received since the last call. A receiver opened again
    /// numbers its packets from 1, so a new one starts over.
    pub fn take_from(&mut self, receiver: &Receiver, on: bool, amount: f64) -> Option<Sample> {
        if self.receiver != Some(receiver.id()) {
            *self = PlayerFilter { receiver: Some(receiver.id()), ..PlayerFilter::default() };
        }
        let samples = receiver.since(self.last.map_or(0, |s| s.packet));
        self.take(&samples, on, amount)
    }
}

/// One filter per player.
#[derive(Default)]
pub struct Views {
    pub players: [PlayerFilter; PLAYERS],
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn samples(start: Instant, from: u64, yaws: &[f64], recenters: u64) -> Vec<Sample> {
        yaws.iter()
            .enumerate()
            .map(|(i, &yaw)| Sample {
                pose: Pose { x: 0.0, y: 0.0, z: 0.0, yaw, pitch: 0.0, roll: 0.0 },
                at: start + Duration::from_micros(16_667 * (from + i as u64)),
                packet: from + i as u64 + 1,
                recenters,
            })
            .collect()
    }

    #[test]
    fn off_gives_the_pose_as_it_came() {
        let mut f = PlayerFilter::default();
        let t = Instant::now();
        let Sample { pose, packet: n, .. } = f.take(&samples(t, 0, &[0.0, 2.0], 0), false, 0.75).unwrap();
        assert_eq!((pose.yaw, n), (2.0, 2));
    }

    #[test]
    fn on_eases_a_step_once_per_packet_and_not_between_them() {
        let mut f = PlayerFilter::default();
        let t = Instant::now();
        f.take(&samples(t, 0, &[0.0], 0), true, 0.75);
        let pose = f.take(&samples(t, 1, &[2.0], 0), true, 0.75).unwrap().pose;
        assert!(pose.yaw > 0.0 && pose.yaw < 2.0, "{}", pose.yaw);
        let again = f.take(&[], true, 0.75).unwrap().pose;
        assert_eq!(again.yaw, pose.yaw, "no new packet, no step");
    }

    #[test]
    fn each_player_s_filter_is_its_own_and_follows_its_switch_and_amount() {
        let mut views = Views::default();
        let t = Instant::now();
        for p in &mut views.players[..2] {
            p.take(&samples(t, 0, &[0.0], 0), true, 0.75);
        }
        let heavy = views.players[0].take(&samples(t, 1, &[2.0], 0), true, 1.0).unwrap().pose.yaw;
        let light = views.players[1].take(&samples(t, 1, &[2.0], 0), true, 0.0).unwrap().pose.yaw;
        assert!(light > heavy, "a lighter amount follows closer: {light} vs {heavy}");
        let off = views.players[1].take(&samples(t, 2, &[3.0], 0), false, 0.0).unwrap().pose.yaw;
        assert_eq!(off, 3.0);
        let on_again = views.players[1].take(&samples(t, 3, &[3.0], 0), true, 0.0).unwrap().pose.yaw;
        assert!((on_again - 3.0).abs() < 1e-5, "turned on again, it starts from the next pose: {on_again}");
    }

    #[test]
    fn switched_on_with_no_packet_since_it_shows_the_last_one() {
        let mut f = PlayerFilter::default();
        let t = Instant::now();
        f.take(&samples(t, 0, &[5.0], 0), false, 0.75);
        let Sample { pose, packet: n, .. } = f.take(&[], true, 0.75).expect("the last packet, not nothing");
        assert_eq!(n, 1);
        assert!((pose.yaw - 5.0).abs() < 1e-5, "{}", pose.yaw);
    }

    fn send(port: u16, yaw: f64, count: u64, rx: &Receiver) {
        let sender = std::net::UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let mut bytes = Vec::new();
        for v in [0.0, 0.0, 0.0, yaw, 0.0, 0.0f64] {
            bytes.extend_from_slice(&v.to_le_bytes());
        }
        for _ in 0..count {
            sender.send_to(&bytes, ("127.0.0.1", port)).unwrap();
        }
        let until = Instant::now() + Duration::from_secs(2);
        while rx.latest().map_or(0, |(_, _, n)| n) < count {
            assert!(Instant::now() < until, "the receiver on {port} took {count} packets");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    #[test]
    fn a_receiver_opened_again_starts_the_filter_over_whatever_its_count() {
        let mut f = PlayerFilter::default();
        let first_port = crate::testing::free_ports();
        let first = Receiver::start(first_port, Vec::new()).unwrap();
        send(first_port, 0.0, 3, &first);
        f.take_from(&first, true, 0.75);
        drop(first);
        let second_port = crate::testing::free_ports();
        let second = Receiver::start(second_port, Vec::new()).unwrap();
        send(second_port, 10.0, 4, &second);
        let Sample { pose, packet: n, .. } = f.take_from(&second, true, 0.75).unwrap();
        assert_eq!(n, 4);
        assert!((pose.yaw - 10.0).abs() < 1e-5, "a fresh filter from the new receiver's first packet: {}", pose.yaw);
    }

    #[test]
    fn a_recenter_or_five_seconds_of_silence_starts_it_fresh() {
        let t = Instant::now();
        let mut f = PlayerFilter::default();
        f.take(&samples(t, 0, &[20.0; 30], 0), true, 0.75);
        let pose = f.take(&samples(t, 30, &[0.0], 1), true, 0.75).unwrap().pose;
        assert!(pose.yaw.abs() < 1e-3, "the recenter's pose is taken as it is: {}", pose.yaw);

        let mut g = PlayerFilter::default();
        g.take(&samples(t, 0, &[0.0], 0), true, 0.75);
        let late = Sample {
            pose: Pose { x: 0.0, y: 0.0, z: 0.0, yaw: 10.0, pitch: 0.0, roll: 0.0 },
            at: t + RECENTER_REARM,
            packet: 2,
            recenters: 0,
        };
        let pose = g.take(&[late], true, 0.75).unwrap().pose;
        assert!((pose.yaw - 10.0).abs() < 1e-3, "{}", pose.yaw);
    }

    #[test]
    fn backends_smooth_the_listed_players_but_those_headstart_s_own_trackers_send_to() {
        let mut file = File { version: 1, ..File::default() };
        file.tracker = Some(crate::settings::TrackerTable {
            port: None,
            smoothing: Some(crate::settings::TrackerSmoothing {
                players: Some(crate::settings::Players::new(vec![1, 3]).unwrap()),
                amount: None,
            }),
            ..Default::default()
        });
        let amount = headshot::smoothing::EXTERNAL_TRACKER_KNOB as f32;
        assert_eq!(for_backends(&file, [None, None]), BackendSmoothing { amount, players: vec![1, 3] });
        assert_eq!(for_backends(&file, [Some(1), None]), BackendSmoothing { amount, players: vec![3] });
        assert_eq!(for_backends(&file, [Some(3), None]), BackendSmoothing { amount, players: vec![1] });
        assert_eq!(for_backends(&file, [Some(3), Some(1)]), BackendSmoothing { amount, players: vec![] }, "the headset is player one and the webcam player three");
        assert_eq!(for_backends(&File::default(), [None, None]).players, Vec::<u8>::new());
    }
}
