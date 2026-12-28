// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Direct3D 11 on the graphics card the headset is on, and the games' shared textures opened there.

use std::time::{Duration, Instant};

use openxr::sys::platform::LUID as XrLuid;
use windows::Win32::Foundation::{HANDLE, HMODULE, LUID};
use windows::Win32::Graphics::Direct3D::{D3D_DRIVER_TYPE_UNKNOWN, D3D_FEATURE_LEVEL, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_12_1};
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Device, ID3D11DeviceContext, ID3D11Query, ID3D11Texture2D, D3D11_CREATE_DEVICE_FLAG, D3D11_QUERY_DESC, D3D11_QUERY_EVENT, D3D11_SDK_VERSION, D3D11_TEXTURE2D_DESC,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIAdapter1, IDXGIFactory4};

/// A game goes round a few textures. More than these are from before it changed something.
const OPEN_AT_MOST: usize = 12;
/// The longest the graphics card is given to finish. With the session's own end it fits into what HeadStart gives VR when
/// it quits.
const FINISH_WITHIN: Duration = Duration::from_millis(800);

pub struct Gpu {
    pub device: ID3D11Device,
    pub context: ID3D11DeviceContext,
    /// Passed by the graphics card once it is done with the copies before it.
    copied: ID3D11Query,
    copying: bool,
    /// By their shared handles, the last used at the end. Holding one open keeps its handle from
    /// being given to another.
    open: Vec<(u64, ID3D11Texture2D)>,
}

impl Gpu {
    /// A device on the card `luid` names, of `least` feature level or better.
    pub fn on(luid: XrLuid, least: i32) -> Result<Gpu, String> {
        let said = |what: &'static str| move |e: windows::core::Error| format!("{what}: {e}");
        let (mut device, mut context, mut level) = (None, None, D3D_FEATURE_LEVEL::default());
        // SAFETY: places for the answers, and the adapter is there for as long as the call.
        unsafe {
            let factory: IDXGIFactory4 = CreateDXGIFactory1().map_err(said("CreateDXGIFactory1"))?;
            let adapter: IDXGIAdapter1 = factory.EnumAdapterByLuid(LUID { LowPart: luid.LowPart, HighPart: luid.HighPart }).map_err(said("finding the graphics card the headset is on"))?;
            let levels = [D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0];
            D3D11CreateDevice(&adapter, D3D_DRIVER_TYPE_UNKNOWN, HMODULE::default(), D3D11_CREATE_DEVICE_FLAG(0), Some(&levels), D3D11_SDK_VERSION, Some(&mut device), Some(&mut level), Some(&mut context))
                .map_err(said("D3D11CreateDevice on the headset's graphics card"))?;
        }
        if level.0 < least {
            return Err(format!("the headset's graphics card has Direct3D feature level {:#x}, and the OpenXR runtime asks for {least:#x}", level.0));
        }
        let (device, context) = (device.expect("made without an error"), context.expect("made without an error"));
        let mut copied = None;
        // SAFETY: a place for the answer.
        unsafe { device.CreateQuery(&D3D11_QUERY_DESC { Query: D3D11_QUERY_EVENT, MiscFlags: 0 }, Some(&mut copied)) }.map_err(said("CreateQuery"))?;
        Ok(Gpu { device, context, copied: copied.expect("made without an error"), copying: false, open: Vec::new() })
    }

    /// The device is there. An error says what became of it.
    pub fn there(&self) -> Result<(), String> {
        // SAFETY: no arguments.
        unsafe { self.device.GetDeviceRemovedReason() }.map_err(|e| format!("Direct3D let go of the headset's graphics card: {e}"))
    }

    /// The texture behind `handle`, which the game says is `size` big.
    pub fn opened(&mut self, handle: u64, size: (u32, u32)) -> Result<ID3D11Texture2D, String> {
        let texture = match self.open.iter().position(|(h, _)| *h == handle) {
            Some(i) => self.open.remove(i).1,
            None => {
                let mut texture: Option<ID3D11Texture2D> = None;
                // SAFETY: a place for the answer. A handle that is not one is refused.
                unsafe { self.device.OpenSharedResource(HANDLE(handle as usize as *mut _), &mut texture) }
                    .map_err(|e| format!("opening the game's picture on the headset's graphics card, which has to be the game's too: {e}"))?;
                texture.expect("opened without an error")
            }
        };
        let mut desc = D3D11_TEXTURE2D_DESC::default();
        // SAFETY: a place for the answer.
        unsafe { texture.GetDesc(&mut desc) };
        if (desc.Width, desc.Height) != size {
            return Err(format!("the game's picture is {}x{}, and the game says {}x{}", desc.Width, desc.Height, size.0, size.1));
        }
        if ![DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB].contains(&desc.Format) || desc.SampleDesc.Count != 1 {
            return Err(format!("the game's picture is DXGI format {} with {} samples, not R8G8B8A8 with one", desc.Format.0, desc.SampleDesc.Count));
        }
        if self.open.len() == OPEN_AT_MOST {
            self.open.remove(0);
        }
        self.open.push((handle, texture.clone()));
        Ok(texture)
    }

    /// Lets go of every texture of a game that is not shown any more. The card must be done with them.
    pub fn close(&mut self) {
        self.open.clear();
    }

    pub fn copy(&self, from: &ID3D11Texture2D, to: &ID3D11Texture2D) {
        // SAFETY: two textures of this device, of one size and one family of formats.
        unsafe { self.context.CopySubresourceRegion(to, 0, 0, 0, 0, from, 0, None) };
    }

    /// Called after the last copy out of a game's picture. The graphics card is sent on its way
    /// here: a runtime may not do that by the frame's end, and [`Gpu::copies_done`] would then find
    /// nothing done a frame later, and that frame's picture be left out.
    pub fn copies_given(&mut self) {
        // SAFETY: an event query has no Begin.
        unsafe {
            self.context.End(&self.copied);
            self.context.Flush();
        }
        self.copying = true;
    }

    /// The graphics card has done every copy it was given.
    pub fn copies_done(&mut self) -> Result<bool, String> {
        if self.copying {
            let mut done = windows::core::BOOL(0);
            // SAFETY: a place for the answer, which stays as it is while there is none.
            unsafe { self.context.GetData(&self.copied, Some((&raw mut done).cast()), size_of_val(&done) as u32, 0) }.map_err(|e| format!("asking whether the last picture is copied: {e}"))?;
            self.copying = !done.as_bool();
        }
        Ok(!self.copying)
    }

    /// Waits until the graphics card has done every copy out of the games' textures that are open, which with a game
    /// keeping it busy are still to come. Called before they are let go of. False where it takes too long.
    #[must_use]
    pub fn finish(&mut self) -> bool {
        if self.open.is_empty() {
            return true;
        }
        self.copies_given();
        let until = Instant::now() + FINISH_WITHIN;
        // An error says that the device is gone, and its work with it.
        while matches!(self.copies_done(), Ok(false)) {
            if Instant::now() >= until {
                return false;
            }
            std::thread::sleep(Duration::from_millis(1));
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use windows::Win32::Graphics::Direct3D11::D3D11_ASYNC_GETDATA_DONOTFLUSH;

    use super::*;
    use crate::vr::game::shared;

    #[test]
    fn a_copy_is_done_by_the_next_look_though_nothing_else_was_asked_of_the_graphics_card() {
        let warp = unsafe {
            let factory: IDXGIFactory4 = CreateDXGIFactory1().unwrap();
            factory.EnumWarpAdapter::<IDXGIAdapter1>().unwrap().GetDesc1().unwrap().AdapterLuid
        };
        let mut gpu = Gpu::on(XrLuid { LowPart: warp.LowPart, HighPart: warp.HighPart }, D3D_FEATURE_LEVEL_11_0.0).unwrap();
        let [(from, _), (to, _)] = [0, 1].map(|_| shared(&gpu.device, (64, 64), DXGI_FORMAT_R8G8B8A8_UNORM));
        // The look itself sends the card on its way, so only the first after a copy tells. A busy
        // PC may need more than one try.
        let done = (1..=10).any(|tries| {
            gpu.copy(&from, &to);
            gpu.copies_given();
            std::thread::sleep(Duration::from_millis(20 * tries));
            let first = gpu.copies_done().unwrap();
            while !gpu.copies_done().unwrap() {
                std::thread::sleep(Duration::from_millis(1));
            }
            first
        });
        assert!(done, "every second picture would be left out");
    }

    #[test]
    fn nothing_is_left_to_the_graphics_card_once_it_has_finished() {
        let warp = unsafe {
            let factory: IDXGIFactory4 = CreateDXGIFactory1().unwrap();
            factory.EnumWarpAdapter::<IDXGIAdapter1>().unwrap().GetDesc1().unwrap().AdapterLuid
        };
        let mut gpu = Gpu::on(XrLuid { LowPart: warp.LowPart, HighPart: warp.HighPart }, D3D_FEATURE_LEVEL_11_0.0).unwrap();
        let size = (1024, 1024);
        let [(_from, handle), (to, _)] = [0, 1].map(|_| shared(&gpu.device, size, DXGI_FORMAT_R8G8B8A8_UNORM));
        let from = gpu.opened(handle, size).unwrap();
        let mut last = None;
        unsafe { gpu.device.CreateQuery(&D3D11_QUERY_DESC { Query: D3D11_QUERY_EVENT, MiscFlags: 0 }, Some(&mut last)) }.unwrap();
        let last: ID3D11Query = last.unwrap();
        for _ in 0..8 {
            gpu.copy(&from, &to);
        }
        unsafe { gpu.context.End(&last) };
        assert!(gpu.finish(), "eight small copies take longer than the card is given");
        let mut done = windows::core::BOOL(0);
        // Asked without sending the card on its way, which this must not be what does.
        unsafe { gpu.context.GetData(&last, Some((&raw mut done).cast()), size_of_val(&done) as u32, D3D11_ASYNC_GETDATA_DONOTFLUSH.0 as u32) }.unwrap();
        assert!(done.as_bool(), "a texture would be let go of while it is copied");
    }
}
