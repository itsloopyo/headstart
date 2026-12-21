// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A pose's six axes as the settings and the page name them. What is done to each is
//! headshot-runtime's ([`headshot::response::Response`]): the last stage before a pose is sent,
//! after the smoothing.

use headshot::pose::Pose;
use headshot::response::Kind;
use serde::{Deserialize, Serialize};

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
