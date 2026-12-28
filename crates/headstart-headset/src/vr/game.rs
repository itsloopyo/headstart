// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The game's side of the hand-over, for the tests: it finds its View, draws into one of three
//! textures that HeadStart does not read, and says which once the graphics card is done with it.

use std::process::{Child, Command, Stdio};
use std::sync::atomic::{fence, AtomicU32, AtomicU64, Ordering};
use std::time::{Duration, Instant};

use openxr::Fovf;
use windows::core::Interface;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE_WARP;
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Device, ID3D11DeviceContext, ID3D11Query, ID3D11Texture2D, D3D11_BIND_RENDER_TARGET, D3D11_BIND_SHADER_RESOURCE, D3D11_CREATE_DEVICE_FLAG, D3D11_QUERY_DESC, D3D11_QUERY_EVENT,
    D3D11_RESOURCE_MISC_SHARED, D3D11_SDK_VERSION, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::IDXGIResource;
use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::System::Memory::{CreateFileMappingW, MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP_READ, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, PAGE_READWRITE};

use super::share::{View, PICTURE_BYTES, PICTURE_VERSION, VIEW_BYTES};

const HOLDS_AT: usize = 168;

/// Shared memory by its name.
struct Block {
    mapping: HANDLE,
    at: MEMORY_MAPPED_VIEW_ADDRESS,
}

impl Block {
    fn over(mapping: HANDLE, access: u32) -> Block {
        let at = unsafe { MapViewOfFile(mapping, access, 0, 0, 0) };
        assert!(!at.Value.is_null());
        Block { mapping, at }
    }

    fn word(&self, i: usize) -> &AtomicU32 {
        unsafe { &*self.at.Value.cast::<AtomicU32>().add(i) }
    }
}

impl Drop for Block {
    fn drop(&mut self) {
        unsafe {
            UnmapViewOfFile(self.at);
            CloseHandle(self.mapping);
        }
    }
}

fn named(what: &str, pid: u32) -> Vec<u16> {
    format!("Local\\HeadStart.{what}.{pid}\0").encode_utf16().collect()
}

/// A texture that other programs can open, and its handle.
pub fn shared(device: &ID3D11Device, size: (u32, u32), format: DXGI_FORMAT) -> (ID3D11Texture2D, u64) {
    let desc = D3D11_TEXTURE2D_DESC {
        Width: size.0,
        Height: size.1,
        MipLevels: 1,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
        CPUAccessFlags: 0,
        MiscFlags: D3D11_RESOURCE_MISC_SHARED.0 as u32,
    };
    let mut texture = None;
    unsafe {
        device.CreateTexture2D(&desc, None, Some(&mut texture)).unwrap();
        let texture: ID3D11Texture2D = texture.unwrap();
        let handle = texture.cast::<IDXGIResource>().unwrap().GetSharedHandle().unwrap();
        (texture, handle.0 as u64)
    }
}

/// One picture's textures: both eyes side by side, and the HUD.
pub struct Slot {
    pub both: ID3D11Texture2D,
    pub hud: ID3D11Texture2D,
    handles: [u64; 2],
}

/// What a picture is said to be drawn from and for.
#[derive(Debug, Clone, Copy)]
pub struct Drawn {
    pub id: u64,
    pub fov: [Fovf; 2],
    /// The View its HUD was laid out by, if it has one.
    pub hud: Option<u64>,
}

/// Windows' own graphics card, which is software.
pub fn software_card() -> ID3D11Device {
    let mut device = None;
    unsafe { D3D11CreateDevice(None, D3D_DRIVER_TYPE_WARP, HMODULE::default(), D3D11_CREATE_DEVICE_FLAG(0), None, D3D11_SDK_VERSION, Some(&mut device), None, None) }.unwrap();
    device.unwrap()
}

/// A process that does nothing until it is ended, for a game to be.
pub struct Process(Child);

impl Process {
    #[allow(clippy::new_without_default)]
    pub fn new() -> Process {
        Process(Command::new("cmd").args(["/d", "/c", "pause"]).stdin(Stdio::piped()).stdout(Stdio::null()).spawn().unwrap())
    }

    pub fn id(&self) -> u32 {
        self.0.id()
    }

    pub fn end(&mut self) {
        self.0.kill().unwrap();
        self.0.wait().unwrap();
    }
}

impl Drop for Process {
    fn drop(&mut self) {
        // It may have been ended already.
        self.0.kill().ok();
        self.0.wait().ok();
    }
}

pub struct Game {
    pid: u32,
    pub device: ID3D11Device,
    context: ID3D11DeviceContext,
    done: ID3D11Query,
    both: (u32, u32),
    hud: (u32, u32),
    slots: Vec<Slot>,
    /// The one it last said it shows.
    shown: Option<usize>,
    frames: u64,
    /// The version of the View it says it reads.
    pub reads: u32,
    picture: Block,
    view: Option<Block>,
}

impl Game {
    /// The game that process `pid` is, whose pictures hold two eyes of `eye` each.
    pub fn new(pid: u32, device: ID3D11Device, eye: (u32, u32), hud: (u32, u32)) -> Game {
        let mut done = None;
        unsafe { device.CreateQuery(&D3D11_QUERY_DESC { Query: D3D11_QUERY_EVENT, MiscFlags: 0 }, Some(&mut done)) }.unwrap();
        let mapping = unsafe { CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE, 0, PICTURE_BYTES as u32, named("Stereo", pid).as_ptr()) };
        assert!(!mapping.is_null());
        let context = unsafe { device.GetImmediateContext() }.unwrap();
        let mut game = Game { pid, device, context, done: done.unwrap(), both: (0, 0), hud, slots: Vec::new(), shown: None, frames: 0, reads: 0, picture: Block::over(mapping, FILE_MAP_WRITE), view: None };
        game.resize(eye);
        game
    }

    /// Makes new textures, for two eyes of `eye` each.
    pub fn resize(&mut self, eye: (u32, u32)) {
        self.resize_both((eye.0 * 2, eye.1));
    }

    /// Makes new textures that are `both` big.
    pub fn resize_both(&mut self, both: (u32, u32)) {
        self.both = both;
        self.shown = None;
        let slot = |_| {
            let (both, both_handle) = shared(&self.device, self.both, DXGI_FORMAT_R8G8B8A8_UNORM);
            let (hud, hud_handle) = shared(&self.device, self.hud, DXGI_FORMAT_R8G8B8A8_UNORM);
            Slot { both, hud, handles: [both_handle, hud_handle] }
        };
        self.slots = (0..3).map(slot).collect();
    }

    fn look(&mut self) -> Option<&Block> {
        if self.view.is_none() {
            let mapping = unsafe { OpenFileMappingW(FILE_MAP_READ, 0, named("View", self.pid).as_ptr()) };
            self.view = (!mapping.is_null()).then(|| Block::over(mapping, FILE_MAP_READ));
        }
        self.view.as_ref()
    }

    /// Where the head is. None while HeadStart has not said so.
    pub fn view(&mut self) -> Option<View> {
        let block = self.look()?;
        // As a game does (`ViewReader::Newest`): what was read while HeadStart wrote is read again.
        let end = Instant::now() + Duration::from_secs(20);
        loop {
            let before = block.word(2).load(Ordering::Acquire);
            let mut copy = [0u8; VIEW_BYTES];
            for (i, bytes) in copy.chunks_exact_mut(4).enumerate() {
                bytes.copy_from_slice(&block.word(i).load(Ordering::Relaxed).to_le_bytes());
            }
            fence(Ordering::Acquire);
            if before % 2 == 0 && block.word(2).load(Ordering::Relaxed) == before {
                return View::parse(&copy);
            }
            assert!(Instant::now() < end, "HeadStart never finished writing where the head is");
            std::thread::yield_now();
        }
    }

    /// The picture that HeadStart is reading.
    pub fn held(&mut self) -> u64 {
        self.look().map_or(0, |b| unsafe { &*b.at.Value.cast::<u8>().add(HOLDS_AT).cast::<AtomicU64>() }.load(Ordering::SeqCst))
    }

    pub fn handle(&self, slot: usize) -> u64 {
        self.slots[slot].handles[0]
    }

    /// A slot to draw into: neither the one it shows nor the one HeadStart is reading.
    pub fn free(&mut self) -> usize {
        let held = self.held();
        (0..self.slots.len()).find(|i| Some(*i) != self.shown && self.slots[*i].handles[0] != held).expect("one of three is free")
    }

    pub fn slot(&self, slot: usize) -> &Slot {
        &self.slots[slot]
    }

    /// Paints the left half of a slot's picture in one colour and the right half in another, and
    /// its HUD in a third.
    pub fn paint(&self, slot: usize, left: [u8; 4], right: [u8; 4], hud: [u8; 4]) {
        let (width, height) = self.both;
        let both: Vec<[u8; 4]> = (0..width * height).map(|i| if i % width < width / 2 { left } else { right }).collect();
        let panel = vec![hud; (self.hud.0 * self.hud.1) as usize];
        unsafe {
            self.context.UpdateSubresource(&self.slot(slot).both, 0, None, both.as_ptr().cast(), width * 4, 0);
            self.context.UpdateSubresource(&self.slot(slot).hud, 0, None, panel.as_ptr().cast(), self.hud.0 * 4, 0);
        }
    }

    /// Waits for the graphics card to be done with everything drawn so far.
    pub fn finish(&self) {
        let mut done = windows::core::BOOL(0);
        unsafe {
            self.context.End(&self.done);
            while !done.as_bool() {
                self.context.GetData(&self.done, Some((&raw mut done).cast()), size_of_val(&done) as u32, 0).unwrap();
            }
        }
    }

    /// Shows a slot, once it is all drawn. None is a flat picture.
    pub fn show(&mut self, slot: usize, drawn: Option<Drawn>) {
        self.finish();
        self.shown = Some(slot);
        let [both, hud] = self.slots[slot].handles;
        self.say(PICTURE_VERSION, both, drawn, if drawn.is_some_and(|d| d.hud.is_some()) { hud } else { 0 });
    }

    /// Shows no picture any more.
    pub fn show_none(&mut self) {
        self.shown = None;
        self.say(PICTURE_VERSION, 0, None, 0);
    }

    /// Fills the block in with a new frame.
    pub fn say(&mut self, version: u32, both: u64, drawn: Option<Drawn>, hud: u64) {
        self.frames += 1;
        let halves = |v: u64| [v as u32, (v >> 32) as u32];
        let mut words = vec![self.both.0, self.both.1, self.reads];
        words.extend([both, self.frames, drawn.and_then(|d| d.hud).unwrap_or(0), drawn.map_or(0, |d| d.id)].into_iter().flat_map(halves));
        for fov in drawn.map_or([Fovf::default(); 2], |d| d.fov) {
            words.extend([fov.angle_left, fov.angle_right, fov.angle_up, fov.angle_down].map(f32::to_bits));
        }
        words.extend(halves(hud));
        words.extend([self.hud.0, self.hud.1]);
        self.begin();
        self.picture.word(1).store(version, Ordering::Relaxed);
        for (i, word) in words.into_iter().enumerate() {
            self.picture.word(3 + i).store(word, Ordering::Relaxed);
        }
        self.picture.word(2).fetch_add(1, Ordering::Release);
        self.picture.word(0).store(u32::from_le_bytes(*b"HST3"), Ordering::Release);
        // The other half of the bargain in ViewBlock::hold.
        fence(Ordering::SeqCst);
    }

    /// Begins to fill the block in, and leaves it at that.
    pub fn begin(&self) {
        self.picture.word(2).fetch_add(1, Ordering::Relaxed);
        fence(Ordering::Release);
    }
}
