// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The two blocks of memory a game and HeadStart talk through while a player is inside the game,
//! each by a name with the game's process id. `Local\HeadStart.View.<id>` is written here and says
//! where the head is; `Local\HeadStart.Stereo.<id>` is written by the game and says what it drew.
//! Little endian, metres, radians and OpenXR's axes: x to the right, y up and z back. A sequence
//! number is odd while the rest is being written.
//!
//! | View | what | | Stereo, version 3 | what |
//! |---|---|---|---|---|
//! | 0 | magic, "HSV1" | | 0 | magic, "HST3" |
//! | 4 | version, 2 | | 4 | version, 3 |
//! | 8 | sequence | | 8 | sequence |
//! | 12 | flags: bit 0, VR is up, bit 1, 164 is given, and bits 8 to 23, the raise | | 12 | width and height of both eyes together, 2 u32 |
//! | 16 | id, u64 | | 20 | version of the View that the game reads, u32 |
//! | 24 | the head's position, 3 f32 | | 24 | the picture's shared handle, u64 |
//! | 36 | the head's orientation, x y z w | | 32 | frames, u64 |
//! | 52 | the left eye, 11 f32 | | 40 | id of the View the HUD was laid out by, u64 |
//! | 96 | the right eye, 11 f32 | | 48 | id of the View it was drawn from, u64 |
//! | 140 | the HUD panel's turn, x y z w | | 56 | the left eye's field of view, 4 f32 |
//! | 156 | width and height for one eye, 2 u32 | | 72 | the right eye's |
//! | 164 | how far the aim goes to a side before the view turns, f32 | | 88 | the HUD's shared handle, u64 |
//! | 168 | holds, u64 | | 96 | the HUD's width and height, 2 u32 |
//! | 176 | its end | | 104 | its end |
//!
//! An eye is its position from the head, 3 f32, its orientation, 4 f32, and its field of view: the
//! angles to the left, right, up and down, 4 f32, as OpenXR gives them. The HUD's panel is straight
//! ahead of the centre once that has been turned by the panel's turn. A game may lay its HUD out by
//! an earlier View than it draws the world from. `holds` is the picture being read, and is written
//! by itself, whatever the sequence is.
//!
//! The raise is how many millimetres higher than it is the head is said to be, for a player who wants to
//! look from higher up. It is in the head's position already. Nothing in the headset goes up with it, so a
//! game takes it off again to work out where the head is from the HUD's panel.
//!
//! A game goes on with the HeadStart it was started with when another is installed, and takes a View
//! of a version it does not read for none. So it says which version it reads, once it has seen a
//! View of any, and 0 until then. That is written by itself as well, and it, the magics and the
//! versions stay where they are in every version of the two blocks.

use std::io;
use std::ptr::null;
use std::sync::atomic::{fence, AtomicU32, AtomicU64, Ordering};

use openxr::{Fovf, Posef, Quaternionf, Vector3f};
use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::System::Memory::{CreateFileMappingW, MapViewOfFile, UnmapViewOfFile, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, PAGE_READWRITE};

use crate::picture::{self, Block};
use crate::DEFAULT_TURN_AT;

pub const VIEW_BYTES: usize = 176;
pub const VIEW_MAGIC: u32 = u32::from_le_bytes(*b"HSV1");
pub const VIEW_VERSION: u32 = 2;
pub const PICTURE_BYTES: usize = 104;
const PICTURE_MAGIC: u32 = u32::from_le_bytes(*b"HST3");
pub const PICTURE_VERSION: u32 = 3;

const VERSION_AT: usize = 1;
const SEQUENCE_AT: usize = 2;
const HOLDS_AT: usize = 42;
const FLAG_UP: u32 = 1;
const FLAG_TURN_AT: u32 = 2;
const RAISE_SHIFT: u32 = 8;

/// Where the head is, for the game to draw from.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct View {
    /// VR is up, and the game should draw for it.
    pub up: bool,
    /// Which one this is. It counts up, and 0 is no pose yet.
    pub id: u64,
    /// In the runtime's LOCAL reference space, and `raise` higher than it is there.
    pub head: Posef,
    /// In millimetres.
    pub raise: u16,
    pub eyes: [Eye; 2],
    /// Which way the HUD's panel is from the centre.
    pub panel: Quaternionf,
    /// What the headset asks for, for one eye, in pixels.
    pub size: (u32, u32),
    /// How far the player's aim goes to either side of straight ahead before the view turns with it.
    pub turn_at: f32,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Eye {
    pub from_head: Posef,
    pub fov: Fovf,
}

impl View {
    /// VR is up, and where the head is is not known yet.
    pub fn unknown(size: (u32, u32)) -> View {
        let eye = Eye { from_head: Posef::IDENTITY, fov: Fovf::default() };
        View { up: true, id: 0, head: Posef::IDENTITY, raise: 0, eyes: [eye; 2], panel: Quaternionf::IDENTITY, size, turn_at: (DEFAULT_TURN_AT as f32).to_radians() }
    }

    /// The same with the head `mm` higher.
    pub fn raised(mut self, mm: u16) -> View {
        self.head.position.y += f32::from(mm) / 1000.0;
        self.raise = mm;
        self
    }

    /// The words of the block from its flags to `holds`.
    fn words(&self) -> Vec<u32> {
        let mut words = vec![FLAG_TURN_AT | if self.up { FLAG_UP } else { 0 } | u32::from(self.raise) << RAISE_SHIFT, self.id as u32, (self.id >> 32) as u32];
        let mut numbers = pose_numbers(&self.head).to_vec();
        for eye in &self.eyes {
            numbers.extend(pose_numbers(&eye.from_head));
            numbers.extend(fov_numbers(&eye.fov));
        }
        numbers.extend([self.panel.x, self.panel.y, self.panel.z, self.panel.w]);
        words.extend(numbers.into_iter().map(f32::to_bits));
        words.extend([self.size.0, self.size.1, self.turn_at.to_bits()]);
        words
    }

    /// Reads a copy of a block, as a game does. None while it is not filled in.
    pub fn parse(block: &[u8; VIEW_BYTES]) -> Option<View> {
        if u32_at(block, 0) != VIEW_MAGIC || u32_at(block, 4) != VIEW_VERSION {
            return None;
        }
        let eye = |at: usize| Eye { from_head: pose_at(block, at), fov: fov_at(block, at + 28) };
        Some(View { up: u32_at(block, 12) & FLAG_UP != 0, id: u64_at(block, 16), head: pose_at(block, 24), raise: (u32_at(block, 12) >> RAISE_SHIFT) as u16, eyes: [eye(52), eye(96)], panel: turn_at(block, 140), size: (u32_at(block, 156), u32_at(block, 160)), turn_at: f32_at(block, 164) })
    }
}

fn pose_numbers(p: &Posef) -> [f32; 7] {
    let (at, turn) = (p.position, p.orientation);
    [at.x, at.y, at.z, turn.x, turn.y, turn.z, turn.w]
}

fn fov_numbers(f: &Fovf) -> [f32; 4] {
    [f.angle_left, f.angle_right, f.angle_up, f.angle_down]
}

fn u32_at(block: &[u8], i: usize) -> u32 {
    u32::from_le_bytes(block[i..i + 4].try_into().expect("four bytes"))
}

fn u64_at(block: &[u8], i: usize) -> u64 {
    u64::from_le_bytes(block[i..i + 8].try_into().expect("eight bytes"))
}

fn f32_at(block: &[u8], i: usize) -> f32 {
    f32::from_bits(u32_at(block, i))
}

fn pose_at(block: &[u8], i: usize) -> Posef {
    let n = |k: usize| f32_at(block, i + k * 4);
    Posef { position: Vector3f { x: n(0), y: n(1), z: n(2) }, orientation: turn_at(block, i + 12) }
}

fn turn_at(block: &[u8], i: usize) -> Quaternionf {
    let n = |k: usize| f32_at(block, i + k * 4);
    Quaternionf { x: n(0), y: n(1), z: n(2), w: n(3) }
}

fn fov_at(block: &[u8], i: usize) -> Fovf {
    let n = |k: usize| f32_at(block, i + k * 4);
    Fovf { angle_left: n(0), angle_right: n(1), angle_up: n(2), angle_down: n(3) }
}

/// A game's View, for as long as VR may be up for it. Dropping it tells the game that VR is not.
pub struct ViewBlock {
    mapping: HANDLE,
    at: MEMORY_MAPPED_VIEW_ADDRESS,
}

// SAFETY: a mapping's handle and its view belong to the process, not to a thread.
unsafe impl Send for ViewBlock {}

impl ViewBlock {
    /// Makes the block, or goes on with the one the game has kept open from an earlier HeadStart.
    pub fn make(pid: u32) -> io::Result<ViewBlock> {
        let name: Vec<u16> = format!("Local\\HeadStart.View.{pid}\0").encode_utf16().collect();
        // SAFETY: a NUL-terminated name, and memory of the paging file's.
        let mapping = unsafe { CreateFileMappingW(INVALID_HANDLE_VALUE, null(), PAGE_READWRITE, 0, VIEW_BYTES as u32, name.as_ptr()) };
        if mapping.is_null() {
            return Err(io::Error::last_os_error());
        }
        // SAFETY: the mapping was just opened, to be written too.
        let at = unsafe { MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0) };
        if at.Value.is_null() {
            let e = io::Error::last_os_error();
            // SAFETY: open, and nothing else has the handle.
            unsafe { CloseHandle(mapping) };
            return Err(e);
        }
        Ok(ViewBlock { mapping, at })
    }

    fn word(&self, i: usize) -> &AtomicU32 {
        assert!(i < VIEW_BYTES / 4);
        // SAFETY: the view is a page or more, aligned as one, for as long as self.
        unsafe { &*self.at.Value.cast::<AtomicU32>().add(i) }
    }

    /// Writes `words` from the word at `from` on. A game that reads meanwhile sees that it did.
    fn write(&self, from: usize, words: &[u32]) {
        let sequence = self.word(SEQUENCE_AT);
        // It is odd already where a HeadStart ended in the middle of this.
        let odd = sequence.load(Ordering::Relaxed) | 1;
        sequence.store(odd, Ordering::Relaxed);
        fence(Ordering::Release);
        self.word(VERSION_AT).store(VIEW_VERSION, Ordering::Relaxed);
        for (i, word) in words.iter().enumerate() {
            self.word(from + i).store(*word, Ordering::Relaxed);
        }
        sequence.store(odd.wrapping_add(1), Ordering::Release);
        // Last, as it says that the rest means something.
        self.word(0).store(VIEW_MAGIC, Ordering::Release);
    }

    pub fn show(&self, view: &View) {
        self.write(3, &view.words());
    }

    /// Says which picture is being read, before it is.
    pub fn hold(&self, handle: u64) {
        // SAFETY: as in `word`, and the place is a multiple of eight bytes.
        let holds = unsafe { &*self.at.Value.cast::<AtomicU32>().add(HOLDS_AT).cast::<AtomicU64>() };
        holds.store(handle, Ordering::SeqCst);
        // The game says which picture is its newest and then looks here; this is written and then
        // the newest looked at again. With a full fence on each side one of the two sees the other.
        fence(Ordering::SeqCst);
    }
}

impl Drop for ViewBlock {
    fn drop(&mut self) {
        self.write(3, &[0]);
        self.hold(0);
        // SAFETY: both are open and only this has them.
        unsafe {
            UnmapViewOfFile(self.at);
            CloseHandle(self.mapping);
        }
    }
}

/// What a game shows.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Shared {
    pub both: picture::Picture,
    /// The game draws from the [`View`] it is given, and from no head tracker. One that does not
    /// says so with version 1 of the layout.
    pub follows: bool,
    /// None is a flat picture, for the screen.
    pub world: Option<World>,
}

/// What a picture of the world around the player is drawn from and for.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct World {
    /// The [`View`] it was drawn from.
    pub id: u64,
    pub fov: [Fovf; 2],
    /// None where there is none, or it is in the picture.
    pub hud: Option<Hud>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Hud {
    /// The [`View`] whose panel it was laid out for.
    pub id: u64,
    pub handle: u64,
    pub width: u32,
    pub height: u32,
}

/// Reads a copy of a game's block in version 1 or 3, as `picture::parse` does version 1 alone. An
/// error where the game cannot read where the head is, whatever it shows.
pub fn parse(block: &[u8; PICTURE_BYTES], after: u32) -> Result<Block<Shared>, String> {
    let mut first: [u8; picture::BYTES] = block[..picture::BYTES].try_into().expect("version 3 is the longer");
    let version = u32_at(block, 4);
    if version == PICTURE_VERSION {
        first[4..8].copy_from_slice(&1u32.to_le_bytes());
    } else if version != 1 && u32_at(block, 0) == PICTURE_MAGIC {
        return Err(format!("the game shares its picture in version {version} of the layout, and this HeadStart reads versions 1 and {PICTURE_VERSION}"));
    }
    let reads = u32_at(block, 20);
    if reads != 0 && reads != VIEW_VERSION && u32_at(block, 0) == PICTURE_MAGIC {
        return Err(format!("the game reads where the head is in version {reads} of the layout, and this HeadStart writes version {VIEW_VERSION}"));
    }
    let both = match picture::parse(&first, after)? {
        Block::Picture(both) => both,
        Block::Empty => return Ok(Block::Empty),
        Block::Torn => return Ok(Block::Torn),
    };
    let id = u64_at(block, 48);
    let world = (version == PICTURE_VERSION && id != 0).then(|| {
        let hud = Hud { id: u64_at(block, 40), handle: u64_at(block, 88), width: u32_at(block, 96), height: u32_at(block, 100) };
        World { id, fov: [fov_at(block, 56), fov_at(block, 72)], hud: (hud.handle != 0).then_some(hud) }
    });
    Ok(Block::Picture(Shared { both, follows: version == PICTURE_VERSION, world }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::picture::Picture;

    fn numbered(from: f32) -> Posef {
        Posef { position: Vector3f { x: from, y: from + 1.0, z: from + 2.0 }, orientation: Quaternionf { x: from + 3.0, y: from + 4.0, z: from + 5.0, w: from + 6.0 } }
    }

    fn fov(from: f32) -> Fovf {
        Fovf { angle_left: from, angle_right: from + 1.0, angle_up: from + 2.0, angle_down: from + 3.0 }
    }

    const PICTURE: Picture = Picture { handle: 0x1_0000_0002, width: 4000, height: 2200, frames: 1 << 40 };

    /// The block at the offsets the table above gives, whatever `parse` reads.
    fn block(version: u32, id: u64, hud: (u64, u32, u32)) -> [u8; PICTURE_BYTES] {
        let mut b = [0u8; PICTURE_BYTES];
        let mut put = |at: usize, bytes: &[u8]| b[at..at + bytes.len()].copy_from_slice(bytes);
        put(0, b"HST3");
        for (at, v) in [(4, version), (8, 6), (12, PICTURE.width), (16, PICTURE.height), (96, hud.1), (100, hud.2)] {
            put(at, &v.to_le_bytes());
        }
        for (at, v) in [(24, PICTURE.handle), (32, PICTURE.frames), (40, 0x9_0000_000A), (48, id), (88, hud.0)] {
            put(at, &v.to_le_bytes());
        }
        for i in 0..8 {
            put(56 + i * 4, &(i as f32 / 10.0).to_le_bytes());
        }
        b
    }

    #[test]
    fn a_view_is_laid_out_as_the_game_reads_it() {
        let pid = u32::MAX - 1;
        let shown = ViewBlock::make(pid).unwrap();
        let view = View { up: true, id: 0x2_0000_0003, head: numbered(1.0), raise: 0, eyes: [Eye { from_head: numbered(10.0), fov: fov(20.0) }, Eye { from_head: numbered(30.0), fov: fov(40.0) }], panel: numbered(47.0).orientation, size: (2064, 2208), turn_at: 0.5 };
        shown.show(&view);
        shown.hold(0x3_0000_0004);
        let read = || {
            let mut b = [0u8; VIEW_BYTES];
            // SAFETY: the view is a page or more, and nothing else writes it.
            unsafe { std::ptr::copy_nonoverlapping(shown.at.Value.cast::<u8>(), b.as_mut_ptr(), VIEW_BYTES) };
            b
        };
        let b = read();
        assert_eq!(&b[..4], b"HSV1");
        assert_eq!([4, 8, 12, 156, 160].map(|i| u32_at(&b, i)), [2, 2, 3, 2064, 2208]);
        assert_eq!(f32_at(&b, 164), 0.5);
        assert_eq!([16, 168].map(|i| u64_at(&b, i)), [0x2_0000_0003, 0x3_0000_0004]);
        let floats: Vec<f32> = (24..156).step_by(4).map(|i| f32_at(&b, i)).collect();
        let counted = |from: u32, n: u32| (from..from + n).map(|v| v as f32);
        let want: Vec<f32> = counted(1, 7).chain(counted(10, 7)).chain(counted(20, 4)).chain(counted(30, 7)).chain(counted(40, 4)).chain(counted(50, 4)).collect();
        assert_eq!(floats, want);
        assert_eq!(View::parse(&b), Some(view));
        let raised = view.raised(300);
        shown.show(&raised);
        let b = read();
        assert_eq!((u32_at(&b, 12), f32_at(&b, 24 + 4)), (3 | 300 << 8, view.head.position.y + 0.3));
        assert_eq!(View::parse(&b), Some(raised));

        let game_has_it = ViewBlock::make(pid).unwrap();
        drop(shown);
        // SAFETY: as above.
        let b: [u8; VIEW_BYTES] = unsafe { game_has_it.at.Value.cast::<[u8; VIEW_BYTES]>().read() };
        assert_eq!((u32_at(&b, 8), u32_at(&b, 12), u64_at(&b, 168)), (6, 0, 0), "the game is told that VR is not up");
    }

    #[test]
    fn a_view_left_half_written_is_written_whole_by_the_next_headstart() {
        let pid = u32::MAX - 2;
        let block = ViewBlock::make(pid).unwrap();
        block.word(SEQUENCE_AT).store(7, Ordering::Relaxed);
        block.show(&View::unknown((10, 20)));
        assert_eq!(block.word(SEQUENCE_AT).load(Ordering::Relaxed), 8);
    }

    #[test]
    fn a_picture_of_the_world_names_its_view_its_fields_of_view_and_its_hud() {
        let read = parse(&block(3, 0x5_0000_0006, (0x7_0000_0008, 1920, 1080)), 6);
        let fov = |from: u32| Fovf { angle_left: from as f32 / 10.0, angle_right: (from + 1) as f32 / 10.0, angle_up: (from + 2) as f32 / 10.0, angle_down: (from + 3) as f32 / 10.0 };
        let world = World { id: 0x5_0000_0006, fov: [fov(0), fov(4)], hud: Some(Hud { id: 0x9_0000_000A, handle: 0x7_0000_0008, width: 1920, height: 1080 }) };
        assert_eq!(read, Ok(Block::Picture(Shared { both: PICTURE, follows: true, world: Some(world) })));
        let read = parse(&block(3, 9, (0, 1920, 1080)), 6);
        assert!(matches!(read, Ok(Block::Picture(Shared { world: Some(World { id: 9, hud: None, .. }), .. }))), "{read:?}");
    }

    #[test]
    fn a_picture_with_no_view_or_in_version_1_is_flat() {
        for b in [block(3, 0, (3, 1, 1)), block(1, 9, (3, 1, 1))] {
            assert_eq!(parse(&b, 6), Ok(Block::Picture(Shared { both: PICTURE, follows: b[4] == 3, world: None })));
        }
    }

    #[test]
    fn a_picture_block_is_torn_empty_or_refused_as_in_version_1() {
        assert_eq!(parse(&block(3, 9, (0, 0, 0)), 8), Ok(Block::Torn));
        assert_eq!(parse(&[0; PICTURE_BYTES], 0), Ok(Block::Empty));
        let mut none = block(3, 9, (0, 0, 0));
        none[24..32].fill(0);
        assert_eq!(parse(&none, 6), Ok(Block::Empty));
        for version in [0, 2, 4] {
            assert!(parse(&block(version, 9, (0, 0, 0)), 6).unwrap_err().contains(&format!("version {version} of the layout, and this HeadStart reads versions 1 and 3")));
        }
        // Whatever it shows, and nothing.
        for (version, reads) in [(1, 1u32), (3, 1), (1, 3), (3, 3)] {
            for shows in [true, false] {
                let mut other = block(version, 9, (0, 0, 0));
                other[20..24].copy_from_slice(&reads.to_le_bytes());
                if !shows {
                    other[24..32].fill(0);
                }
                assert_eq!(parse(&other, 6), Err(format!("the game reads where the head is in version {reads} of the layout, and this HeadStart writes version 2")));
                other[20..24].copy_from_slice(&2u32.to_le_bytes());
                assert_eq!(matches!(parse(&other, 6), Ok(Block::Picture(_))), shows);
            }
        }
        let mut other = block(3, 9, (0, 0, 0));
        other[0] = b'X';
        assert!(parse(&other, 6).unwrap_err().contains("starts with"));
    }
}
