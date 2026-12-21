// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! How far each axis of the webcam's pose goes for how far the head went: headshot-runtime's
//! response curve ([`headshot::response`]) and a sensitivity that scales what it gives. The last
//! stage before a pose is sent, after the smoothing.

use headshot::pose::Pose;
use headshot::response::{Curve, Kind};
use serde::{Deserialize, Serialize};

pub const SENSITIVITY_RANGE: std::ops::RangeInclusive<f64> = 0.1..=5.0;

/// One axis: its curve, and the sensitivity that scales what the curve gives.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct AxisResponse {
    pub sensitivity: f64,
    pub curve: Curve,
}

impl Default for AxisResponse {
    fn default() -> AxisResponse {
        AxisResponse { sensitivity: 1.0, curve: Curve::default() }
    }
}

impl AxisResponse {
    pub fn apply(&self, v: f64) -> f64 {
        self.curve.respond(v) * self.sensitivity
    }
}

/// One of a pose's six axes.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Axis {
    Yaw,
    Pitch,
    Roll,
    X,
    Y,
    Z,
}

impl Axis {
    pub const ALL: [Axis; 6] = [Axis::Yaw, Axis::Pitch, Axis::Roll, Axis::X, Axis::Y, Axis::Z];

    /// The axis as headshot-runtime names it.
    pub fn runtime(self) -> headshot::response::Axis {
        use headshot::response::Axis as Runtime;
        match self {
            Axis::Yaw => Runtime::Yaw,
            Axis::Pitch => Runtime::Pitch,
            Axis::Roll => Runtime::Roll,
            Axis::X => Runtime::X,
            Axis::Y => Runtime::Y,
            Axis::Z => Runtime::Z,
        }
    }

    /// Yaw, pitch and roll turn, in degrees; x, y and z move, in centimetres.
    pub fn kind(self) -> Kind {
        self.runtime().kind()
    }
}

/// Something for each of a pose's six axes.
#[derive(Debug, Clone, Copy, PartialEq, Default, Serialize)]
pub struct Axes<T> {
    pub yaw: T,
    pub pitch: T,
    pub roll: T,
    pub x: T,
    pub y: T,
    pub z: T,
}

impl<T> Axes<T> {
    pub fn from_fn(mut of: impl FnMut(Axis) -> T) -> Axes<T> {
        Axes { yaw: of(Axis::Yaw), pitch: of(Axis::Pitch), roll: of(Axis::Roll), x: of(Axis::X), y: of(Axis::Y), z: of(Axis::Z) }
    }

    pub fn get(&self, axis: Axis) -> &T {
        match axis {
            Axis::Yaw => &self.yaw,
            Axis::Pitch => &self.pitch,
            Axis::Roll => &self.roll,
            Axis::X => &self.x,
            Axis::Y => &self.y,
            Axis::Z => &self.z,
        }
    }
}

impl Axes<f64> {
    pub fn of(pose: &Pose) -> Axes<f64> {
        Axes { yaw: pose.yaw, pitch: pose.pitch, roll: pose.roll, x: pose.x, y: pose.y, z: pose.z }
    }
}

/// The webcam's response. The default sends every pose as it is.
pub type Response = Axes<AxisResponse>;

impl Response {
    /// `pose` as it is sent. Its quaternion is left as tracked: only the six values go out.
    pub fn apply(&self, pose: &Pose) -> Pose {
        Pose {
            yaw: self.yaw.apply(pose.yaw),
            pitch: self.pitch.apply(pose.pitch),
            roll: self.roll.apply(pose.roll),
            x: self.x.apply(pose.x),
            y: self.y.apply(pose.y),
            z: self.z.apply(pose.z),
            ..*pose
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_default_response_leaves_every_value_of_a_pose_as_it_is_to_the_bit() {
        for v in [0.0, -0.0, 1e-300, -1e-300, 0.001, 0.1 + 0.2, -7.75, 29.999999, -45.0, 179.99, -180.0, 1234.5678] {
            assert_eq!(AxisResponse::default().apply(v).to_bits(), v.to_bits(), "{v} came back with other bits");
        }
        let pose = Pose { x: -1.25, y: 0.1 + 0.2, z: -0.0, yaw: 33.3, pitch: -12.000001, roll: 1e-9, capture_ns: 7, ..Pose::ZERO };
        assert_eq!(Response::default().apply(&pose), pose);
    }

    #[test]
    fn the_sensitivity_scales_what_the_curve_gives() {
        let curve = Curve::from_stored(true, &[headshot::response::Point { x: 30.0, y: 120.0 }], &[]).unwrap();
        let axis = AxisResponse { sensitivity: 0.5, curve };
        assert_eq!(axis.apply(30.0), 60.0);
        assert_eq!(axis.apply(-30.0), -60.0);
        assert_eq!(axis.apply(12.0), curve.respond(12.0) * 0.5);
    }
}
