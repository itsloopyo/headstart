// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart Camera: the picture of the webcam HeadStart tracks with, shared with other apps
//! as a camera they can pick. The capture offers its newest colour frame to a [`tap::Tap`],
//! and a publisher on a thread of its own hands it to the system.

#[cfg(windows)]
mod image_digest;
#[cfg(target_os = "linux")]
pub mod linux;
pub mod share;
pub mod tap;
pub mod wire;
#[cfg(windows)]
pub mod windows;

/// What other apps list the camera as.
pub const NAME: &str = "HeadStart Camera";

/// Whether a camera the system lists is this one, by its id there and the name it gives. Windows
/// adds to the name that it is a virtual one. HeadStart must never track with it: its picture is
/// the one HeadStart tracks with. Other virtual cameras are the player's to choose.
pub fn is_own(id: &str, name: &str) -> bool {
    let id = id.to_ascii_lowercase();
    name.starts_with(NAME) && (id.contains("swd#vcamdevapi#") || id.contains("v4l2loopback"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_headstart_s_own_camera_is_its_own() {
        let windows = r"\\?\SWD#VCAMDEVAPI#b9a3#{e5323777-f976-4f5b-9b55-b94699c46e44}\global";
        let linux = "v4l2#platform:v4l2loopback-001#0";
        assert!(is_own(windows, "HeadStart Camera (Windows Virtual Camera)"));
        assert!(is_own(linux, "HeadStart Camera"));
        assert!(!is_own(windows, "DroidCam Video (Windows Virtual Camera)"));
        assert!(!is_own(linux, "OBS Virtual Camera"));
        assert!(!is_own(r"\\?\usb#vid_045e&pid_0772&mi_00#7&1", "HeadStart Camera"));
        assert!(!is_own("v4l2#vid_045e&pid_0772&mi_00#usb-0000:02:00.0-11#0", "Microsoft LifeCam Studio"));
    }
}
