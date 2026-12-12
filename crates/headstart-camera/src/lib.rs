// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart Camera: the picture of the webcam HeadStart tracks with, shared with other apps
//! as a camera they can pick. The capture offers its newest colour frame to a [`tap::Tap`],
//! and a publisher on a thread of its own hands it to the system.

pub mod tap;
pub mod wire;
#[cfg(windows)]
pub mod windows;

/// What other apps list the camera as.
pub const NAME: &str = "HeadStart Camera";
