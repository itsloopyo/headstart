// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The picture a game shares: the block of memory it says it in, by the name
//! `Local\HeadStart.Stereo.<process id>` (native/common/src/stereo/stereo_share.h, whose layout
//! this is).

pub const BYTES: usize = 48;
const MAGIC: u32 = u32::from_le_bytes(*b"HST3");
const VERSION: u32 = 1;

/// Both eyes' pictures in one, the left eye's on the left, each as wide as the game's own.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Picture {
    /// The DXGI shared handle of the texture.
    pub handle: u64,
    /// Of the two together, in pixels.
    pub width: u32,
    pub height: u32,
    /// Counts up as the game shows each frame.
    pub frames: u64,
}

/// What one read of a game's block found.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Block<P = Picture> {
    /// The game shows no picture this way, or has not said so yet.
    Empty,
    /// The game was writing meanwhile, so it says nothing either way.
    Torn,
    Picture(P),
}

/// Why a game's block does not read, in English.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Unread {
    /// It is laid out another way: the game still has the HeadStart loaded that was here before
    /// an update.
    OtherVersion(String),
    /// Windows would not have it read.
    Failed(String),
}

/// Where the pictures are read from: the games' memory, or a test's.
pub trait Pictures {
    fn read(&mut self, pid: u32) -> Result<Block, Unread>;
    /// Lets go of every game but these.
    fn keep(&mut self, pids: &[u32]);
}

/// Reads a copy of a block, whose own `sequence` was read again after the copy as `after`. An
/// error says how it is laid out.
pub fn parse(block: &[u8; BYTES], after: u32) -> Result<Block, String> {
    let u32_at = |i: usize| u32::from_le_bytes(block[i..i + 4].try_into().expect("four bytes"));
    let u64_at = |i: usize| u64::from_le_bytes(block[i..i + 8].try_into().expect("eight bytes"));
    // The game writes the magic last as it makes the block.
    match (u32_at(0), u32_at(4)) {
        (0, _) => return Ok(Block::Empty),
        (MAGIC, VERSION) => {}
        (MAGIC, version) => return Err(format!("the game shares its picture in version {version} of the layout, and this HeadStart reads version {VERSION}")),
        (magic, _) => return Err(format!("the game's shared picture starts with {magic:#010x}, not {MAGIC:#010x}")),
    }
    let before = u32_at(8);
    if before % 2 == 1 || before != after {
        return Ok(Block::Torn);
    }
    let picture = Picture { width: u32_at(12), height: u32_at(16), handle: u64_at(24), frames: u64_at(32) };
    Ok(if picture.handle == 0 { Block::Empty } else { Block::Picture(picture) })
}

#[cfg(windows)]
pub use mapped::{runs, Mapped};

#[cfg(windows)]
mod mapped {
    use std::collections::BTreeMap;
    use std::io;
    use std::sync::atomic::{fence, AtomicU32, Ordering};

    use windows_sys::Win32::Foundation::{CloseHandle, ERROR_FILE_NOT_FOUND, ERROR_INVALID_PARAMETER, HANDLE, WAIT_OBJECT_0, WAIT_TIMEOUT};
    use windows_sys::Win32::System::Memory::{MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP_READ, MEMORY_MAPPED_VIEW_ADDRESS};
    use windows_sys::Win32::System::Threading::{OpenProcess, WaitForSingleObject, PROCESS_SYNCHRONIZE};

    use super::{parse, Block, Pictures, Unread};

    /// A read that finds the game writing is tried this often before it is left for the next look.
    const TRIES: usize = 8;
    const SEQUENCE_AT: usize = 8;
    /// The least that Windows maps.
    const PAGE: usize = 4096;

    /// A running game, which its block outlives here.
    struct Game(HANDLE);

    impl Game {
        /// None once it has exited.
        fn open(pid: u32) -> io::Result<Option<Game>> {
            // SAFETY: no pointers.
            let process = unsafe { OpenProcess(PROCESS_SYNCHRONIZE, 0, pid) };
            if process.is_null() {
                let e = io::Error::last_os_error();
                return if e.raw_os_error() == Some(ERROR_INVALID_PARAMETER as i32) { Ok(None) } else { Err(e) };
            }
            Ok(Some(Game(process)))
        }

        fn runs(&self) -> io::Result<bool> {
            // SAFETY: the process is open to wait for, for as long as self.
            match unsafe { WaitForSingleObject(self.0, 0) } {
                WAIT_TIMEOUT => Ok(true),
                WAIT_OBJECT_0 => Ok(false),
                _ => Err(io::Error::last_os_error()),
            }
        }
    }

    /// Whether `pid` is a process that has not ended, as far as Windows says.
    pub fn runs(pid: u32) -> bool {
        Game::open(pid).ok().flatten().is_some_and(|game| game.runs().unwrap_or(false))
    }

    impl Drop for Game {
        fn drop(&mut self) {
            // SAFETY: open, and only this has it.
            unsafe { CloseHandle(self.0) };
        }
    }

    struct View {
        game: Game,
        mapping: HANDLE,
        at: MEMORY_MAPPED_VIEW_ADDRESS,
    }

    // SAFETY: a process's or a mapping's handle and its view belong to the process, not to a thread.
    unsafe impl Send for View {}

    impl View {
        /// None while the process has made no block, and once it has exited.
        fn open(pid: u32) -> io::Result<Option<View>> {
            let Some(game) = Game::open(pid)? else { return Ok(None) };
            let name: Vec<u16> = format!("Local\\HeadStart.Stereo.{pid}\0").encode_utf16().collect();
            // SAFETY: the name is NUL-terminated.
            let mapping = unsafe { OpenFileMappingW(FILE_MAP_READ, 0, name.as_ptr()) };
            if mapping.is_null() {
                let e = io::Error::last_os_error();
                return if e.raw_os_error() == Some(ERROR_FILE_NOT_FOUND as i32) { Ok(None) } else { Err(e) };
            }
            // All of it, which is a page at the least, however little of that the game asked for: the
            // rest reads as zeros.
            // SAFETY: the mapping was just opened to read.
            let at = unsafe { MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) };
            if at.Value.is_null() {
                let e = io::Error::last_os_error();
                // SAFETY: the mapping is open, and nothing else has its handle.
                unsafe { CloseHandle(mapping) };
                return Err(e);
            }
            Ok(Some(View { game, mapping, at }))
        }

        /// `parse` is given a copy of the block's first `N` bytes and its sequence as it was after.
        fn read<const N: usize, P: PartialEq>(&self, parse: impl Fn(&[u8; N], u32) -> Result<Block<P>, String>) -> Result<Block<P>, Unread> {
            const { assert!(N <= PAGE) };
            if !self.game.runs().map_err(|e| Unread::Failed(format!("looking whether the game still runs: {e}")))? {
                return Ok(Block::Empty);
            }
            let bytes = self.at.Value.cast::<u8>();
            // SAFETY: the view is a page or more, aligned as one, for as long as self.
            let sequence = unsafe { &*bytes.add(SEQUENCE_AT).cast::<AtomicU32>() };
            for _ in 0..TRIES {
                let before = sequence.load(Ordering::Acquire);
                let mut block = [0u8; N];
                for (i, b) in block.iter_mut().enumerate() {
                    // SAFETY: as above. The game may write it meanwhile, which the sequence tells.
                    *b = unsafe { bytes.add(i).read_volatile() };
                }
                fence(Ordering::Acquire);
                let after = sequence.load(Ordering::Relaxed);
                block[SEQUENCE_AT..SEQUENCE_AT + 4].copy_from_slice(&before.to_le_bytes());
                let read = parse(&block, after).map_err(Unread::OtherVersion)?;
                if read != Block::Torn {
                    return Ok(read);
                }
                std::hint::spin_loop();
            }
            Ok(Block::Torn)
        }
    }

    impl Drop for View {
        fn drop(&mut self) {
            // SAFETY: both are open and only this has them.
            unsafe {
                UnmapViewOfFile(self.at);
                CloseHandle(self.mapping);
            }
        }
    }

    /// The games' own blocks.
    #[derive(Default)]
    pub struct Mapped {
        views: BTreeMap<u32, View>,
    }

    impl Mapped {
        /// The block of `pid` as `parse` makes it out ([`View::read`]).
        pub(crate) fn read_as<const N: usize, P: PartialEq>(&mut self, pid: u32, parse: impl Fn(&[u8; N], u32) -> Result<Block<P>, String>) -> Result<Block<P>, Unread> {
            if let Some(view) = self.views.get(&pid) {
                return view.read(parse);
            }
            match View::open(pid).map_err(|e| Unread::Failed(format!("opening the picture process {pid} shares: {e}")))? {
                Some(view) => {
                    let read = view.read(parse);
                    self.views.insert(pid, view);
                    read
                }
                None => Ok(Block::Empty),
            }
        }

        pub(crate) fn keep_only(&mut self, pids: &[u32]) {
            self.views.retain(|pid, _| pids.contains(pid));
        }
    }

    impl Pictures for Mapped {
        fn read(&mut self, pid: u32) -> Result<Block, Unread> {
            self.read_as(pid, parse)
        }

        fn keep(&mut self, pids: &[u32]) {
            self.keep_only(pids);
        }
    }

    #[cfg(test)]
    mod tests {
        use windows_sys::Win32::Foundation::INVALID_HANDLE_VALUE;
        use windows_sys::Win32::System::Memory::{CreateFileMappingW, FILE_MAP_WRITE, PAGE_READWRITE};

        use super::super::{Picture, BYTES};
        use super::*;

        /// The block as a game makes it, under this test process's id.
        #[test]
        fn a_block_is_read_from_the_name_the_game_gives_it_and_again_as_it_changes() {
            let pid = std::process::id();
            let mut pictures = Mapped::default();
            assert_eq!(pictures.read(pid), Ok(Block::Empty), "no block yet");
            let name: Vec<u16> = format!("Local\\HeadStart.Stereo.{pid}\0").encode_utf16().collect();
            let mapping = unsafe { CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE, 0, BYTES as u32, name.as_ptr()) };
            assert!(!mapping.is_null());
            let game = unsafe { MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, BYTES) };
            assert!(!game.Value.is_null());
            assert_eq!(pictures.read(pid), Ok(Block::Empty), "made, and not filled in yet");
            let mut picture = Picture { handle: 0x4000_1a42, width: 5120, height: 1440, frames: 7 };
            for sequence in [2, 4] {
                let block = super::super::tests::block(sequence, &picture);
                unsafe { std::ptr::copy_nonoverlapping(block.as_ptr(), game.Value.cast::<u8>(), BYTES) };
                assert_eq!(pictures.read(pid), Ok(Block::Picture(picture)));
                picture.frames += 1;
            }
            pictures.keep(&[]);
            assert!(pictures.views.is_empty());
            unsafe {
                UnmapViewOfFile(game);
                CloseHandle(mapping);
            }
            assert_eq!(pictures.read(pid), Ok(Block::Empty), "the block goes with the game");
        }

        /// Windows keeps a process that has exited for as long as somebody has it open.
        #[test]
        fn a_game_that_is_let_go_of_is_not_held_open() {
            let mut game = std::process::Command::new("cmd").args(["/d", "/c", "pause"]).stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::null()).spawn().unwrap();
            let pid = game.id();
            let name: Vec<u16> = format!("Local\\HeadStart.Stereo.{pid}\0").encode_utf16().collect();
            let mapping = unsafe { CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE, 0, BYTES as u32, name.as_ptr()) };
            let mut pictures = Mapped::default();
            pictures.read(pid).unwrap();
            unsafe { CloseHandle(mapping) };
            game.kill().unwrap();
            game.wait().unwrap();
            drop(game);
            assert!(Game::open(pid).unwrap().is_some(), "held open while it is read");
            pictures.keep(&[]);
            let end = std::time::Instant::now() + std::time::Duration::from_secs(10);
            while Game::open(pid).unwrap().is_some() {
                assert!(std::time::Instant::now() < end, "still held open");
                std::thread::sleep(std::time::Duration::from_millis(20));
            }
        }

        /// The block outlives a game that is killed or crashes for as long as it is open here.
        #[test]
        fn a_picture_is_gone_with_the_process_that_left_it() {
            let mut game = std::process::Command::new("cmd").args(["/d", "/c", "pause"]).stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::null()).spawn().unwrap();
            let pid = game.id();
            let name: Vec<u16> = format!("Local\\HeadStart.Stereo.{pid}\0").encode_utf16().collect();
            let mapping = unsafe { CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE, 0, BYTES as u32, name.as_ptr()) };
            let block = unsafe { MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, BYTES) };
            assert!(!block.Value.is_null());
            let picture = Picture { handle: 9, width: 5120, height: 1440, frames: 7 };
            unsafe { std::ptr::copy_nonoverlapping(super::super::tests::block(2, &picture).as_ptr(), block.Value.cast::<u8>(), BYTES) };
            let mut pictures = Mapped::default();
            for _ in 0..2 {
                assert_eq!(pictures.read(pid), Ok(Block::Picture(picture)));
            }
            game.kill().unwrap();
            game.wait().unwrap();
            for _ in 0..2 {
                assert_eq!(pictures.read(pid), Ok(Block::Empty));
            }
            unsafe {
                UnmapViewOfFile(block);
                CloseHandle(mapping);
            }
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    pub(crate) fn block(sequence: u32, p: &Picture) -> [u8; BYTES] {
        let mut block = [0u8; BYTES];
        for (i, v) in [0x3354_5348, 1, sequence, p.width, p.height].into_iter().enumerate() {
            block[i * 4..i * 4 + 4].copy_from_slice(&u32::to_le_bytes(v));
        }
        block[24..32].copy_from_slice(&p.handle.to_le_bytes());
        block[32..40].copy_from_slice(&p.frames.to_le_bytes());
        block
    }

    const PICTURE: Picture = Picture { handle: 0x1_0000_0002, width: 3840, height: 1080, frames: 1 << 40 };

    fn with(at: usize, value: u32) -> [u8; BYTES] {
        let mut block = block(6, &PICTURE);
        block[at..at + 4].copy_from_slice(&value.to_le_bytes());
        block
    }

    #[test]
    fn a_whole_block_is_its_picture() {
        assert_eq!(parse(&block(6, &PICTURE), 6), Ok(Block::Picture(PICTURE)));
    }

    #[test]
    fn a_block_with_no_handle_or_not_filled_in_yet_is_no_picture() {
        assert_eq!(parse(&block(6, &Picture { handle: 0, ..PICTURE }), 6), Ok(Block::Empty));
        assert_eq!(parse(&with(0, 0), 6), Ok(Block::Empty));
    }

    #[test]
    fn a_block_read_while_the_game_writes_it_is_torn() {
        assert_eq!(parse(&block(7, &PICTURE), 7), Ok(Block::Torn));
        assert_eq!(parse(&block(6, &PICTURE), 7), Ok(Block::Torn));
        assert_eq!(parse(&block(6, &PICTURE), 8), Ok(Block::Torn));
    }

    #[test]
    fn a_block_of_another_kind_or_version_is_refused_by_what_it_is() {
        assert!(parse(&with(0, 0x3254_5348), 6).unwrap_err().contains("0x32545348"));
        assert!(parse(&with(4, 2), 6).unwrap_err().contains("version 2 of the layout"));
    }
}
