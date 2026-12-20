// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Webcam head tracking on headshot-runtime's session, sending OpenTrack UDP: the camera, the
//! session that gives the runtime its frames, and the sender.

pub mod broadcast;
#[cfg(windows)]
pub mod camera;
#[cfg(not(windows))]
#[path = "camera_linux.rs"]
pub mod camera;
pub mod exposure;
pub mod focus;
pub mod log;
pub mod priority;
pub mod response;
pub mod restore;
pub mod session;
