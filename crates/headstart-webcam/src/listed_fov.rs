// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Webcams whose diagonal field of view their maker lists, by USB vendor and product id.
//!
//! The tracker builds depth from the head's size in the picture and the field of view, and
//! sideways and vertical position from the size alone, so a wrong field of view stretches or
//! squashes depth against the other two. With a camera above or beside the player that turns
//! a move straight back into a move back and down or across: a LifeCam Studio run at 57
//! degrees against its listed 75 read 40 cm back as about 50 cm back and 17 cm down, in a
//! model fitted to a Tobii recording (headshot-runtime's bench notes, 2026-11-21).

/// A camera's listed diagonal field of view.
#[derive(Debug, Clone, Copy, PartialEq, serde::Serialize)]
pub struct ListedFov {
    pub product: &'static str,
    pub fov_deg: f64,
}

/// (vendor id, product id, product, diagonal field of view, where the field of view is listed).
/// The USB ids are from http://www.linux-usb.org/usb.ids (2026.06.26) unless a row says
/// otherwise. Only a camera whose maker states one fixed diagonal is here: a selectable one
/// (Logitech Brio, Razer Kiyo Pro, Anker PowerConf C200), one whose figure is not called
/// diagonal (Logitech C925e, Razer Kiyo) and one the maker's own pages disagree on (Logitech
/// C270 at 55 or 60, C615 at 74 or 78) are left to the player's setting. The figure is taken as
/// the diagonal of the picture the camera gives; a camera that crops a narrower picture than
/// the one its maker measured is not corrected for.
const LISTED: &[(u16, u16, &str, f64, &str)] = &[
    // Microsoft's datasheets, as Farnell and Newegg keep them.
    (0x045e, 0x0772, "Microsoft LifeCam Studio", 75.0, "https://www.farnell.com/datasheets/3680339.pdf"),
    (0x045e, 0x075d, "Microsoft LifeCam Cinema", 73.0, "https://www.farnell.com/datasheets/3684415.pdf"),
    (0x045e, 0x0779, "Microsoft LifeCam HD-3000", 68.5, "https://www.farnell.com/datasheets/1728895.pdf"),
    (0x045e, 0x0810, "Microsoft LifeCam HD-3000", 68.5, "https://www.farnell.com/datasheets/1728895.pdf"),
    (0x045e, 0x0728, "Microsoft LifeCam VX-5000", 55.0, "https://images10.newegg.com/Manufacturer-Brochure/Manufacturer_Brochure_26-105-217.pdf"),
    // Logitech gives the C920's and C922's horizontal and vertical too (70.42 by 43.3), which
    // make 78 across a 16:9 picture.
    (0x046d, 0x082d, "Logitech C920", 78.0, "https://support.logi.com/hc/en-us/articles/360023307294-C920-Technical-Specifications"),
    (0x046d, 0x0892, "Logitech C920", 78.0, "https://support.logi.com/hc/en-us/articles/360023307294-C920-Technical-Specifications"),
    (0x046d, 0x08e5, "Logitech C920", 78.0, "https://support.logi.com/hc/en-us/articles/360023307294-C920-Technical-Specifications"),
    (0x046d, 0x085c, "Logitech C922 Pro Stream", 78.0, "https://support.logi.com/hc/en-us/articles/17368770389655-C922-Pro-Stream-Webcam-Technical-Specifications"),
    (0x046d, 0x0843, "Logitech C930e", 90.0, "https://logitech.com/content/dam/logitech/en/video-collaboration/pdf/c930e-datasheet.pdf"),
    (0x046d, 0x081b, "Logitech C310", 60.0, "https://www.logitech.com/en-us/products/webcams/c310-hd-webcam.960-000585.html"),
    // 75 is the StreamCam's diagonal across a 16:9 picture; its headline 78 is not.
    (0x046d, 0x0893, "Logitech StreamCam", 75.0, "https://support.logi.com/hc/en-us/articles/360042528854-StreamCam-Technical-Specifications"),
    // USB id from https://linux-hardware.org/?id=usb:046d-094c (not in usb.ids).
    (0x046d, 0x094c, "Logitech Brio 100", 58.0, "https://docs.rs-online.com/d84b/A700000015333858.pdf"),
    // USB id from https://linux-hardware.org/?id=usb:0fd9-0078 (not in usb.ids).
    (0x0fd9, 0x0078, "Elgato Facecam", 82.0, "https://help.elgato.com/hc/en-us/articles/4404226510733-Elgato-Facecam-Technical-Specifications"),
];

/// The listed field of view of the camera with this Media Foundation symbolic link, which
/// carries the USB ids as `vid_XXXX&pid_XXXX`. None for a camera not listed, or one that is
/// not on USB.
pub fn listed_fov(symbolic_link: &str) -> Option<ListedFov> {
    let link = symbolic_link.to_ascii_lowercase();
    let id = |key: &str| {
        let at = link.find(key)? + key.len();
        u16::from_str_radix(link.get(at..at + 4)?, 16).ok()
    };
    let (vid, pid) = (id("vid_")?, id("pid_")?);
    LISTED.iter().find(|r| r.0 == vid && r.1 == pid).map(|r| ListedFov { product: r.2, fov_deg: r.3 })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_lifecam_studio_is_found_by_its_link() {
        let link = r"\\?\usb#vid_045e&pid_0772&mi_00#b&35047469&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\global";
        assert_eq!(listed_fov(link), Some(ListedFov { product: "Microsoft LifeCam Studio", fov_deg: 75.0 }));
        assert_eq!(listed_fov(&link.to_ascii_uppercase()).map(|l| l.fov_deg), Some(75.0));
    }

    #[test]
    fn a_camera_not_listed_or_not_on_usb_has_none() {
        assert_eq!(listed_fov(r"\\?\usb#vid_ffff&pid_0001&mi_00#x\global"), None);
        assert_eq!(listed_fov(r"\\?\root#camera#0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\global"), None);
        assert_eq!(listed_fov(r"\\?\usb#vid_045e&pid_07"), None);
    }

    #[test]
    fn every_listed_camera_is_listed_once_with_a_source() {
        for (i, a) in LISTED.iter().enumerate() {
            assert!(LISTED[i + 1..].iter().all(|b| (b.0, b.1) != (a.0, a.1)), "{:04x}:{:04x} is listed twice", a.0, a.1);
            assert!(a.4.starts_with("https://"), "{} has no source", a.2);
            assert!((30.0..=120.0).contains(&a.3), "{} is listed at {}", a.2, a.3);
        }
    }
}
