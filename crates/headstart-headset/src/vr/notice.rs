// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the player reads in the headset about a game that has no picture for it. Drawn by GDI, which finds the letters of
//! every language in the fonts Windows has.

use windows::Win32::Graphics::Direct3D11::{ID3D11Device, ID3D11Texture2D, D3D11_BIND_SHADER_RESOURCE, D3D11_SUBRESOURCE_DATA, D3D11_TEXTURE2D_DESC, D3D11_USAGE_IMMUTABLE};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SAMPLE_DESC};
use windows_sys::Win32::Foundation::RECT;
use windows_sys::Win32::Graphics::Gdi::{
    CreateCompatibleDC, CreateDIBSection, CreateFontW, DeleteDC, DeleteObject, DrawTextW, GdiFlush, SelectObject, SetBkMode, SetTextColor, ANTIALIASED_QUALITY, BITMAPINFO, BITMAPINFOHEADER, BI_RGB,
    CLIP_DEFAULT_PRECIS, DEFAULT_CHARSET, DIB_RGB_COLORS, DT_CALCRECT, DT_CENTER, DT_NOPREFIX, DT_WORDBREAK, FW_NORMAL, OUT_DEFAULT_PRECIS, TRANSPARENT,
};

pub const SIZE: (u32, u32) = (1600, 700);
const MARGIN: i32 = 90;
/// Of the letters' em, in pixels, as large as fits.
const TALL: [i32; 4] = [68, 58, 48, 38];
const BACKGROUND: [u8; 4] = [16, 19, 26, 255];
/// GDI's 0x00BBGGRR.
const INK: u32 = 0x00F5_F0EB;

/// Segoe UI has no Chinese, Japanese or Korean letters, and GDI takes each from whichever font it links first.
fn face(text: &str) -> &'static str {
    let has = |range: std::ops::RangeInclusive<char>| text.chars().any(|c| range.contains(&c));
    if has('\u{3040}'..='\u{30FF}') {
        "Yu Gothic UI"
    } else if has('\u{AC00}'..='\u{D7A3}') {
        "Malgun Gothic"
    } else if has('\u{4E00}'..='\u{9FFF}') {
        "Microsoft YaHei UI"
    } else {
        "Segoe UI"
    }
}

/// The pixels of `text` on a panel of [`SIZE`], as red, green, blue and alpha.
pub fn drawn(text: &str) -> Result<Vec<[u8; 4]>, String> {
    let (width, height) = (SIZE.0 as i32, SIZE.1 as i32);
    let wide: Vec<u16> = text.encode_utf16().chain([0]).collect();
    let header = BITMAPINFOHEADER { biSize: size_of::<BITMAPINFOHEADER>() as u32, biWidth: width, biHeight: -height, biPlanes: 1, biBitCount: 32, biCompression: BI_RGB, ..Default::default() };
    let info = BITMAPINFO { bmiHeader: header, ..Default::default() };
    let mut bits = std::ptr::null_mut();
    // SAFETY: what is made here is let go of here, the letters last of all as the device has them until then, and the
    // section's pixels are read before that.
    unsafe {
        let dc = CreateCompatibleDC(std::ptr::null_mut());
        let section = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &mut bits, std::ptr::null_mut(), 0);
        if dc.is_null() || section.is_null() {
            return Err("Windows gives no memory to write the headset's message in".into());
        }
        let bitmap_before = SelectObject(dc, section);
        let pixels = std::slice::from_raw_parts_mut(bits.cast::<[u8; 4]>(), (width * height) as usize);
        pixels.fill([BACKGROUND[2], BACKGROUND[1], BACKGROUND[0], 0]);
        SetBkMode(dc, TRANSPARENT as i32);
        SetTextColor(dc, INK);
        let face: Vec<u16> = face(text).encode_utf16().chain([0]).collect();
        let how = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
        for (i, tall) in TALL.into_iter().enumerate() {
            let font = CreateFontW(-tall, 0, 0, 0, FW_NORMAL as i32, 0, 0, 0, DEFAULT_CHARSET as u32, OUT_DEFAULT_PRECIS as u32, CLIP_DEFAULT_PRECIS as u32, ANTIALIASED_QUALITY as u32, 0, face.as_ptr());
            let font_before = SelectObject(dc, font);
            let mut needs = RECT { left: 0, top: 0, right: width - 2 * MARGIN, bottom: 0 };
            DrawTextW(dc, wide.as_ptr(), -1, &mut needs, how | DT_CALCRECT);
            let fits = needs.bottom <= height - 2 * MARGIN && needs.right <= width - 2 * MARGIN;
            if fits || i == TALL.len() - 1 {
                let top = (height - needs.bottom) / 2;
                let mut at = RECT { left: MARGIN, top: top.max(0), right: width - MARGIN, bottom: height };
                DrawTextW(dc, wide.as_ptr(), -1, &mut at, how);
            }
            SelectObject(dc, font_before);
            DeleteObject(font);
            if fits {
                break;
            }
        }
        GdiFlush();
        let rgba = pixels.iter().map(|&[b, g, r, _]| [r, g, b, 255]).collect();
        SelectObject(dc, bitmap_before);
        DeleteObject(section);
        DeleteDC(dc);
        Ok(rgba)
    }
}

pub fn texture(device: &ID3D11Device, text: &str) -> Result<ID3D11Texture2D, String> {
    let pixels = drawn(text)?;
    let desc = D3D11_TEXTURE2D_DESC {
        Width: SIZE.0,
        Height: SIZE.1,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R8G8B8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_IMMUTABLE,
        BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
        ..Default::default()
    };
    let from = D3D11_SUBRESOURCE_DATA { pSysMem: pixels.as_ptr().cast(), SysMemPitch: SIZE.0 * 4, SysMemSlicePitch: 0 };
    let mut texture = None;
    // SAFETY: the pixels are as many as the texture is said to have, and are there for as long as the call.
    unsafe { device.CreateTexture2D(&desc, Some(&from), Some(&mut texture)) }.map_err(|e| format!("a texture for the headset's message: {e}"))?;
    Ok(texture.expect("made without an error"))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// How many of the pixels are not the background's, and whether any of those are at the edge.
    fn written(text: &str) -> (usize, bool) {
        let pixels = drawn(text).unwrap();
        assert_eq!(pixels.len(), (SIZE.0 * SIZE.1) as usize);
        assert!(pixels.iter().all(|p| p[3] == 255), "the panel is not seen through");
        let (width, height) = (SIZE.0 as usize, SIZE.1 as usize);
        let ink: Vec<usize> = (0..pixels.len()).filter(|i| pixels[*i] != BACKGROUND).collect();
        let edge = ink.iter().any(|i| i % width < 40 || i % width >= width - 40 || i / width < 20 || i / width >= height - 20);
        (ink.len(), edge)
    }

    #[test]
    #[ignore = "writes a picture of each language's messages to HEADSTART_NOTICES, for eyes to look at"]
    fn every_language_is_written() {
        let into = std::path::PathBuf::from(std::env::var("HEADSTART_NOTICES").unwrap());
        for file in std::fs::read_dir(concat!(env!("CARGO_MANIFEST_DIR"), "/../../locales")).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "json")) {
            let texts: serde_json::Value = serde_json::from_slice(&std::fs::read(&file).unwrap()).unwrap();
            let write = |name: &str, text: &str| {
                std::fs::write(into.join(format!("{}{name}.rgba", file.file_stem().unwrap().to_str().unwrap())), drawn(text).unwrap().concat()).unwrap();
            };
            let Some(text) = texts.get("game.renderer.unsupported").and_then(|t| t.as_str()) else { continue };
            write("", &text.replace("{renderer}", "Vulkan"));
            let server = |texts: &serde_json::Value| texts["status.why.others_server"].as_str().unwrap().to_string();
            let english = serde_json::from_slice(&std::fs::read(file.with_file_name("en.json")).unwrap()).unwrap();
            write("-server", &format!("{}\n\n{}", server(&texts), server(&english)));
        }
    }

    #[test]
    fn a_message_is_written_within_its_panel_however_long_it_is() {
        assert_eq!(written(""), (0, false));
        let (one, edge) = written("Look at your monitor.");
        assert!(one > 1000 && !edge, "{one}");
        let long = "HeadStart has no picture of the game to show in the headset. ".repeat(6);
        let (more, edge) = written(&long);
        assert!(more > one && !edge, "{more}");
    }
}
