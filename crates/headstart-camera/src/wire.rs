// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What goes from HeadStart to the media source in Windows' camera service: a pipe's name and
//! the picture's shape once, then frames. The service runs as another account and reads what any
//! program of the user's can write, so everything here is checked before it is used. A frame
//! carries no stride or offset: its length follows from the shape alone, and any other is refused.

#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing))]

/// The pictures of one camera: NV12, its rows tightly packed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Shape {
    pub width: u32,
    pub height: u32,
    /// Frames a second, as a fraction.
    pub fps: (u32, u32),
}

#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum Refused {
    #[error("a picture of {0}x{1}")]
    Size(u32, u32),
    #[error("a frame rate of {0}/{1}")]
    Rate(u32, u32),
    #[error("a pipe name of another form")]
    PipeName,
    #[error("a header that is not a frame's")]
    Header,
    #[error("a frame of {got} bytes where {want} were due")]
    Length { got: u32, want: u32 },
    #[error("a {got_width}x{got_height} frame on a {width}x{height} camera")]
    OtherSize { got_width: u32, got_height: u32, width: u32, height: u32 },
}

const SMALLEST: u32 = 16;
const LARGEST: u32 = 4096;
const FASTEST: u32 = 240;

impl Shape {
    /// The shape, if it is one a camera could have. NV12 halves both sides for its colour, so
    /// both are even.
    pub fn new(width: u32, height: u32, fps: (u32, u32)) -> Result<Shape, Refused> {
        let side = |n: u32| (SMALLEST..=LARGEST).contains(&n) && n % 2 == 0;
        if !side(width) || !side(height) {
            return Err(Refused::Size(width, height));
        }
        let (num, den) = fps;
        if den == 0 || num < den || u64::from(num) > u64::from(den) * u64::from(FASTEST) {
            return Err(Refused::Rate(num, den));
        }
        Ok(Shape { width, height, fps })
    }

    /// Bytes in a frame: brightness, then colour at half size.
    pub fn frame_len(&self) -> usize {
        self.luma_len() / 2 * 3
    }

    pub fn luma_len(&self) -> usize {
        self.width as usize * self.height as usize
    }

    /// A black picture.
    pub fn black(&self) -> Vec<u8> {
        let mut frame = vec![16; self.frame_len()];
        frame.iter_mut().skip(self.luma_len()).for_each(|b| *b = 128);
        frame
    }
}

pub const HEADER_LEN: usize = 20;
const MAGIC: [u8; 4] = *b"HSCF";
/// Part of the pipe's name as well, so that a HeadStart and a media source of different versions
/// do not find each other.
pub const VERSION: u32 = 1;

/// What goes ahead of each frame: the magic, then four numbers, little-endian.
pub fn header(shape: &Shape) -> [u8; HEADER_LEN] {
    let mut out = [0; HEADER_LEN];
    let words = [MAGIC, VERSION.to_le_bytes(), shape.width.to_le_bytes(), shape.height.to_le_bytes(), (shape.frame_len() as u32).to_le_bytes()];
    out.iter_mut().zip(words.as_flattened()).for_each(|(o, b)| *o = *b);
    out
}

/// Whether a header is that of a frame of `shape`.
pub fn check_header(bytes: &[u8; HEADER_LEN], shape: &Shape) -> Result<(), Refused> {
    let (magic, numbers) = bytes.split_at(MAGIC.len());
    let mut numbers = numbers.chunks_exact(4).map(|n| n.iter().rev().fold(0, |v, b| v << 8 | u32::from(*b)));
    let mut next = || numbers.next().ok_or(Refused::Header);
    if magic != MAGIC || next()? != VERSION {
        return Err(Refused::Header);
    }
    let (got_width, got_height, got) = (next()?, next()?, next()?);
    if (got_width, got_height) != (shape.width, shape.height) {
        return Err(Refused::OtherSize { got_width, got_height, width: shape.width, height: shape.height });
    }
    let want = shape.frame_len() as u32;
    if got != want {
        return Err(Refused::Length { got, want });
    }
    Ok(())
}

const PIPE_PREFIX: &str = r"\\.\pipe\HeadstartCamera.1.";
const PIPE_RANDOM: usize = 32;
/// The most UTF-16 units a pipe's name may have.
pub const PIPE_NAME_LEN: usize = PIPE_PREFIX.len() + PIPE_RANDOM;

pub fn pipe_name(random: [u8; PIPE_RANDOM / 2]) -> String {
    let hex: String = random.iter().map(|b| format!("{b:02x}")).collect();
    format!("{PIPE_PREFIX}{hex}")
}

/// The service opens the name it is given, so only a local pipe of HeadStart's form passes: not a
/// file, another program's pipe or a pipe on another computer.
pub fn check_pipe_name(name: &str) -> Result<(), Refused> {
    let random = name.strip_prefix(PIPE_PREFIX).ok_or(Refused::PipeName)?;
    if random.len() == PIPE_RANDOM && random.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')) {
        Ok(())
    } else {
        Err(Refused::PipeName)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn shape() -> Shape {
        Shape::new(1280, 720, (30, 1)).unwrap()
    }

    #[test]
    fn only_a_shape_a_camera_could_have_is_taken() {
        assert_eq!(shape().frame_len(), 1280 * 720 * 3 / 2);
        for (w, h) in [(0, 720), (1280, 0), (1281, 720), (1280, 721), (4098, 720), (1280, u32::MAX - 1), (14, 14)] {
            assert_eq!(Shape::new(w, h, (30, 1)), Err(Refused::Size(w, h)));
        }
        for (n, d) in [(30, 0), (0, 1), (1, 2), (241, 1), (u32::MAX, 1), (0, 0)] {
            assert_eq!(Shape::new(1280, 720, (n, d)), Err(Refused::Rate(n, d)));
        }
        assert!(Shape::new(4096, 4096, (30000, 1001)).is_ok());
        assert!(Shape::new(640, 480, (u32::MAX, u32::MAX)).is_ok());
    }

    #[test]
    fn a_header_passes_only_for_the_shape_it_was_written_for() {
        let good = header(&shape());
        assert_eq!(check_header(&good, &shape()), Ok(()));
        let other = Shape::new(640, 480, (30, 1)).unwrap();
        assert!(matches!(check_header(&good, &other), Err(Refused::OtherSize { .. })));
        // Every byte matters: one changed anywhere is refused.
        for at in 0..HEADER_LEN {
            for flip in [1, 0x80] {
                let mut bad = good;
                bad[at] ^= flip;
                assert!(check_header(&bad, &shape()).is_err(), "byte {at} changed by {flip:#x} passed");
            }
        }
    }

    #[test]
    fn a_length_other_than_the_shape_s_is_refused() {
        for got in [0, 1, u32::MAX, shape().frame_len() as u32 - 1, shape().frame_len() as u32 + 1] {
            let mut bad = header(&shape());
            bad[16..20].copy_from_slice(&got.to_le_bytes());
            assert_eq!(check_header(&bad, &shape()), Err(Refused::Length { got, want: 1_382_400 }));
        }
    }

    #[test]
    fn only_a_local_pipe_of_headstart_s_own_is_opened() {
        let good = pipe_name([0xab; 16]);
        assert_eq!(check_pipe_name(&good), Ok(()));
        assert_eq!(good.encode_utf16().count(), PIPE_NAME_LEN);
        let bad = [
            "",
            r"\\.\pipe\lsass",
            r"\\evil\pipe\HeadstartCamera.1.abababababababababababababababab",
            r"\\.\pipe\HeadstartCamera.1.ABABABABABABABABABABABABABABABAB",
            r"\\.\pipe\HeadstartCamera.1.abab",
            r"\\.\pipe\HeadstartCamera.1.ababababababababababababababab\..",
            r"\\.\pipe\HeadstartCamera.2.abababababababababababababababab",
            r"C:\Windows\win.ini",
        ];
        for name in bad {
            assert_eq!(check_pipe_name(name), Err(Refused::PipeName), "{name}");
        }
        assert!(check_pipe_name(&format!("{good}a")).is_err());
    }
}
