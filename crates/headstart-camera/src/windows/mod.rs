// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera on Windows 11: a virtual camera Windows makes for this user for as long as this
//! process holds it, whose media source (crates/headstart-camera-source) Windows' camera
//! service loads, and the pipe the frames go to that source by.

mod pipe;
mod publish;
pub mod setup;
mod virtual_camera;

use windows_core::GUID;

pub use pipe::{Server, Stop, FOR_THE_CAMERA_SERVICE};
pub use publish::{publish, Stopper};
pub use virtual_camera::VirtualCamera;

/// Whether this Windows has virtual cameras.
pub fn supported() -> bool {
    VirtualCamera::supported()
}

/// A whole picture: NV12, its rows tightly packed.
pub type Frame = Vec<u8>;

/// The media source's CLSID, which setup registers for every user. A new media source takes a new
/// one, and the last goes to `EARLIER_SOURCES`: the camera service keeps the DLL it has loaded for a
/// CLSID, whatever is registered for it later, and can run for as long as the computer does.
pub const SOURCE: GUID = GUID::from_u128(0x0485c20d_41f2_421a_bab2_43c6deb8c420);
/// v0.1.4 to v0.1.6 had the first. Its picture was black after the stream first stopped.
pub const EARLIER_SOURCES: [GUID; 1] = [GUID::from_u128(0x5d991f2d_99f7_4a13_878f_1b0c1e57a13c)];
/// The attributes of the virtual camera that tell the source what to serve: the pipe's name, and
/// the pictures' size and rate, each packed in 64 bits as Media Foundation packs them.
pub const SOURCE_PIPE: GUID = GUID::from_u128(0x2c30b2b8_23e5_4789_a4e3_fbbd4e897e7e);
pub const SOURCE_SIZE: GUID = GUID::from_u128(0xcc973106_62e2_4ff4_b643_a75b5bbfe110);
pub const SOURCE_RATE: GUID = GUID::from_u128(0x9a0f6c1e_4b7d_4e55_9d0c_63f2f1a7be21);
