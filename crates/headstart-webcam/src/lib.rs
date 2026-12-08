// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Webcam head tracking with headshot-runtime's tracker, sending OpenTrack UDP: the camera,
//! the session that runs the tracker on it, and the sender.

pub mod broadcast;
#[cfg(windows)]
pub mod camera;
#[cfg(not(windows))]
#[path = "camera_linux.rs"]
pub mod camera;
pub mod exposure;
pub mod focus;
pub mod listed_fov;
pub mod live;
pub mod log;
pub mod priority;
pub mod restore;
pub mod session;
pub mod tilt;
