// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart's v4l2loopback device, as its producer.

use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::{AsRawFd, OwnedFd};
use std::os::unix::fs::OpenOptionsExt;
use std::path::PathBuf;

use headshot_v4l2::v4l2::{self, ioctl, Plain};

use crate::share::Why;
use crate::wire::Shape;
use crate::NAME;

const OUTPUT: u32 = 2;
const FIELD_NONE: u32 = 1;
const COLORSPACE_SMPTE170M: u32 = 1;
const YUYV: u32 = u32::from_le_bytes(*b"YUYV");
const DRIVER: &[u8] = b"v4l2 loopback\0";

/// VIDIOC_TRY_FMT: what S_FMT would set, without setting it.
const TRY_FMT: u64 = 3 << 30 | 208 << 16 | (b'V' as u64) << 8 | 64;

/// The device nodes with HeadStart's label, whoever made them.
pub fn nodes() -> io::Result<Vec<PathBuf>> {
    let dir = match std::fs::read_dir("/sys/class/video4linux") {
        Ok(dir) => dir,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(e) => return Err(e),
    };
    let mut out = Vec::new();
    for entry in dir {
        let entry = entry?;
        // (A device can go between the listing and the read.)
        if std::fs::read_to_string(entry.path().join("name")).is_ok_and(|n| n.trim() == NAME) {
            out.push(PathBuf::from("/dev").join(entry.file_name()));
        }
    }
    out.sort();
    Ok(out)
}

pub struct Device {
    file: File,
    fd: OwnedFd,
    /// Of the pictures it takes, which are another session's while an app still holds it at them.
    pub size: (u32, u32),
}

fn failed(what: &str, e: io::Error) -> Why {
    match e.raw_os_error() {
        Some(libc::EACCES | libc::EPERM) => Why::Denied(format!("{what}: {e}")),
        _ => Why::Other(format!("{what}: {e}")),
    }
}

fn find() -> Result<(File, OwnedFd), Why> {
    let nodes = nodes().map_err(|e| failed("listing the video devices", e))?;
    for node in nodes {
        let what = format!("opening {}", node.display());
        let file = OpenOptions::new().read(true).write(true).custom_flags(libc::O_NONBLOCK).open(&node).map_err(|e| failed(&what, e))?;
        let fd = OwnedFd::from(file.try_clone().map_err(|e| failed(&what, e))?);
        let mut cap = v4l2::Capability::zeroed();
        ioctl(&fd, v4l2::QUERYCAP, &mut cap).map_err(|e| failed(&what, e))?;
        // A webcam could be called anything.
        if cap.driver.starts_with(DRIVER) {
            return Ok((file, fd));
        }
    }
    Err(Why::NotSetUp)
}

/// Makes this the device's producer, and returns the size its pictures are to have.
fn set_format(fd: &OwnedFd, shape: Shape) -> Result<(u32, u32), Why> {
    let mut format = v4l2::PixFormat {
        kind: OUTPUT.into(),
        width: shape.width,
        height: shape.height,
        pixelformat: YUYV,
        field: FIELD_NONE,
        bytesperline: shape.width * 2,
        sizeimage: shape.width * 2 * shape.height,
        ..Plain::zeroed()
    };
    format.rest[0] = COLORSPACE_SMPTE170M;
    // A second producer is refused here.
    ioctl(fd, v4l2::S_FMT, &mut format).map_err(|e| match e.raw_os_error() {
        Some(libc::EBUSY | libc::EINVAL) => Why::InUse,
        _ => failed("setting the camera's format", e),
    })?;
    // An app that holds the device keeps it at the format it had.
    if format.pixelformat != YUYV || Shape::new(format.width, format.height, shape.fps).is_err() || format.bytesperline != format.width * 2 {
        return Err(Why::InUse);
    }
    let mut rate = v4l2::StreamParm { kind: OUTPUT, numerator: shape.fps.1, denominator: shape.fps.0, ..Plain::zeroed() };
    ioctl(fd, v4l2::S_PARM, &mut rate).map_err(|e| failed("setting the camera's frame rate", e))?;
    Ok((format.width, format.height))
}

impl Device {
    pub fn open(shape: Shape) -> Result<Device, Why> {
        let (file, fd) = find()?;
        let size = set_format(&fd, shape)?;
        Ok(Device { file, fd, size })
    }

    /// One whole picture.
    pub fn write(&mut self, yuyv: &[u8]) -> Result<(), Why> {
        match self.file.write(yuyv) {
            Ok(n) if n == yuyv.len() => Ok(()),
            Ok(n) => Err(Why::Other(format!("the camera took {n} bytes of a picture's {}", yuyv.len()))),
            Err(e) if e.raw_os_error() == Some(libc::EBUSY) => Err(Why::InUse),
            Err(e) => Err(failed("writing a picture", e)),
        }
    }

    /// Whether an app has the camera open to show it. One that does holds the device at its
    /// format, so the device would set no other. (v4l2loopback has an event for this, which says
    /// nothing of an app that was there first.)
    pub fn viewed(&self) -> Result<bool, Why> {
        let (width, height) = if self.size == (640, 480) { (320, 240) } else { (640, 480) };
        let mut format = v4l2::PixFormat { kind: OUTPUT.into(), width, height, pixelformat: YUYV, field: FIELD_NONE, ..Plain::zeroed() };
        loop {
            // SAFETY: the request's number is that of this struct, which the kernel reads and writes.
            if unsafe { libc::ioctl(self.fd.as_raw_fd(), TRY_FMT as _, &mut format) } >= 0 {
                return Ok((format.width, format.height) == self.size);
            }
            let e = io::Error::last_os_error();
            if e.kind() != io::ErrorKind::Interrupted {
                return Err(failed("asking whether an app shows the camera", e));
            }
        }
    }
}
