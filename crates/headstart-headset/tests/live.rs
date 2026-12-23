// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The screen in a real headset, with this process as the game. It never starts SteamVR: have it
//! running with the headset on first. For twenty seconds a test picture stands in front of the
//! player, red to the left eye and blue to the right, with a grid of squares that must look
//! square, and the poses the game would get are printed. A white square goes along the middle
//! row, two steps a second: if it stands still, SteamVR kept the first picture it was given.
//!
//! cargo test -p headstart-headset --test live -- --ignored --nocapture

#![cfg(windows)]

use std::net::UdpSocket;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use headstart_headset::picture::{Mapped, BYTES};
use headstart_headset::screen::{Kept, State};
use headstart_headset::steamvr::Installed;
use headstart_headset::{vrpath, Headset};
use windows::core::Interface;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE_HARDWARE;
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D, D3D11_BIND_RENDER_TARGET, D3D11_BIND_SHADER_RESOURCE, D3D11_BOX, D3D11_CREATE_DEVICE_FLAG, D3D11_RESOURCE_MISC_SHARED,
    D3D11_SDK_VERSION, D3D11_SUBRESOURCE_DATA, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::IDXGIResource;
use windows_sys::Win32::Foundation::{CloseHandle, INVALID_HANDLE_VALUE};
use windows_sys::Win32::System::Memory::{CreateFileMappingW, MapViewOfFile, UnmapViewOfFile, FILE_MAP_WRITE, PAGE_READWRITE};

const EYE: (u32, u32) = (1280, 720);
const SQUARE: u32 = 80;

fn colour(x: u32, y: u32) -> [u8; 4] {
    let (right, x) = (x >= EYE.0, x % EYE.0);
    let light = if (x / SQUARE + y / SQUARE) % 2 == 0 { 220 } else { 60 };
    if right { [0, 0, light, 255] } else { [light, 0, 0, 255] }
}

/// Both eyes' test pictures, as a texture other processes can open.
fn picture() -> (ID3D11Device, ID3D11Texture2D, u64) {
    let (width, height) = (EYE.0 * 2, EYE.1);
    let mut pixels = Vec::with_capacity((width * height * 4) as usize);
    for y in 0..height {
        for x in 0..width {
            pixels.extend(colour(x, y));
        }
    }
    let desc = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R8G8B8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
        CPUAccessFlags: 0,
        MiscFlags: D3D11_RESOURCE_MISC_SHARED.0 as u32,
    };
    let data = D3D11_SUBRESOURCE_DATA { pSysMem: pixels.as_ptr().cast(), SysMemPitch: width * 4, SysMemSlicePitch: 0 };
    let (mut device, mut texture) = (None, None);
    unsafe {
        D3D11CreateDevice(None, D3D_DRIVER_TYPE_HARDWARE, HMODULE::default(), D3D11_CREATE_DEVICE_FLAG(0), None, D3D11_SDK_VERSION, Some(&mut device), None, None).unwrap();
        let device: ID3D11Device = device.unwrap();
        device.CreateTexture2D(&desc, Some(&data), Some(&mut texture)).unwrap();
        device.GetImmediateContext().unwrap().Flush();
        let texture: ID3D11Texture2D = texture.unwrap();
        let handle = texture.cast::<IDXGIResource>().unwrap().GetSharedHandle().unwrap();
        (device, texture, handle.0 as u64)
    }
}

/// Moves the white square to `step` along the middle row of each eye.
fn move_square(context: &ID3D11DeviceContext, texture: &ID3D11Texture2D, step: u32) {
    let steps = EYE.0 / SQUARE;
    let y = EYE.1 / SQUARE / 2 * SQUARE;
    for eye in [0, EYE.0] {
        for (step, white) in [(step + steps - 1, false), (step, true)] {
            let x = eye + step % steps * SQUARE;
            let pixels = (if white { [255; 4] } else { colour(x, y) }).repeat((SQUARE * SQUARE) as usize);
            let area = D3D11_BOX { left: x, top: y, front: 0, right: x + SQUARE, bottom: y + SQUARE, back: 1 };
            unsafe { context.UpdateSubresource(texture, 0, Some(&area), pixels.as_ptr().cast(), SQUARE * 4, 0) };
        }
    }
    unsafe { context.Flush() };
}

/// The block a game shares its picture in (native/common/src/stereo/stereo_share.h).
struct Block {
    mapping: *mut core::ffi::c_void,
    at: *mut u32,
}

impl Block {
    fn new() -> Block {
        let name: Vec<u16> = format!("Local\\HeadStart.Stereo.{}\0", std::process::id()).encode_utf16().collect();
        unsafe {
            let mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE, 0, BYTES as u32, name.as_ptr());
            assert!(!mapping.is_null());
            let at = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, BYTES).Value;
            assert!(!at.is_null());
            Block { mapping, at: at.cast() }
        }
    }

    fn shown(&self, handle: u64, frames: u64) {
        let (handle, frames, sequence) = ([handle as u32, (handle >> 32) as u32], [frames as u32, (frames >> 32) as u32], frames as u32 * 2);
        let words = [0x3354_5348, 1, sequence - 1, EYE.0 * 2, EYE.1, 0, handle[0], handle[1], frames[0], frames[1]];
        for (i, word) in words.into_iter().enumerate().skip(1).chain([(0, words[0]), (2, sequence)]) {
            unsafe { self.at.add(i).write_volatile(word) };
        }
    }
}

impl Drop for Block {
    fn drop(&mut self) {
        unsafe {
            UnmapViewOfFile(windows_sys::Win32::System::Memory::MEMORY_MAPPED_VIEW_ADDRESS { Value: self.at.cast() });
            CloseHandle(self.mapping);
        }
    }
}

#[test]
#[ignore = "needs SteamVR running already and somebody in the headset"]
fn a_test_picture_stands_in_the_headset_and_its_poses_arrive() {
    assert!(vrpath::server_runs().unwrap(), "SteamVR is not running: start it, put the headset on and run this again");
    let (device, texture, handle) = picture();
    let context = unsafe { device.GetImmediateContext() }.unwrap();
    let block = Block::new();
    let port = UdpSocket::bind("127.0.0.1:0").unwrap();
    port.set_nonblocking(true).unwrap();
    let lines = Arc::new(Mutex::new(Vec::new()));
    let log = {
        let lines = lines.clone();
        Box::new(move |line: &str| {
            println!("{line}");
            lines.lock().unwrap().push(line.to_string());
        })
    };
    let registry = vrpath::file_in(&PathBuf::from(std::env::var_os("LOCALAPPDATA").unwrap()));
    let pid = std::process::id();
    let headset = Headset::start(Installed::new(registry), Mapped::default(), port.local_addr().unwrap(), vec![pid], Kept::default(), log).unwrap();
    headset.follow(true);
    let (start, mut packets, mut said) = (Instant::now(), 0u32, Instant::now());
    for frame in 1.. {
        if start.elapsed() > Duration::from_secs(20) {
            break;
        }
        move_square(&context, &texture, start.elapsed().as_millis() as u32 / 500);
        block.shown(handle, frame);
        let mut packet = [0u8; 64];
        while port.recv(&mut packet).is_ok() {
            packets += 1;
            if said.elapsed() > Duration::from_secs(1) {
                said = Instant::now();
                let pose: [f64; 6] = std::array::from_fn(|i| f64::from_le_bytes(packet[i * 8..i * 8 + 8].try_into().unwrap()));
                println!("x {:.1} y {:.1} z {:.1} cm, yaw {:.1} pitch {:.1} roll {:.1}", pose[0], pose[1], pose[2], pose[3], pose[4], pose[5]);
            }
        }
        std::thread::sleep(Duration::from_millis(11));
    }
    let state = headset.state();
    drop(headset);
    assert_eq!(state, State::Showing(pid));
    assert!(packets > 1000, "{packets} poses in twenty seconds");
    let lines = lines.lock().unwrap();
    assert!(lines.iter().all(|l| !l.contains("m high") && !l.contains("its shape is left")), "{lines:?}");
}
