// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The keyboard and mouse on Linux by Windows virtual-key code, which the settings store keys
//! by: each code read as the X keysyms it stands for. Keys only X sees, so a game under Wine
//! and Headstart read the same keyboard; under a Wayland desktop only while an XWayland window
//! (the game's) has the focus.

use crate::process::x11;

/// The X keysyms a Windows virtual-key code stands for; empty for one with none.
pub fn keysyms(vk: u8) -> Vec<u32> {
    let one = |k: u32| vec![k];
    match vk {
        // Letters: X keeps both cases, and the keymap lists the lower one first.
        b'A'..=b'Z' => vec![u32::from(vk) + 0x20, u32::from(vk)],
        b'0'..=b'9' => one(u32::from(vk)),
        0x70..=0x87 => one(0xffbe + u32::from(vk - 0x70)), // F1-F24
        0x60..=0x69 => one(0xffb0 + u32::from(vk - 0x60)), // numpad 0-9
        0x08 => one(0xff08),                               // Backspace
        0x09 => one(0xff09),                               // Tab
        0x0D => one(0xff0d),                               // Enter
        0x10 => vec![0xffe1, 0xffe2],                      // Shift
        0x11 => vec![0xffe3, 0xffe4],                      // Ctrl
        0x12 => vec![0xffe9, 0xffea, 0xfe03],              // Alt, AltGr
        0x13 => one(0xff13),                               // Pause
        0x14 => one(0xffe5),                               // Caps Lock
        0x1B => one(0xff1b),                               // Esc
        0x20 => one(0x20),                                 // Space
        0x21 => one(0xff55),                               // Page Up
        0x22 => one(0xff56),                               // Page Down
        0x23 => one(0xff57),                               // End
        0x24 => one(0xff50),                               // Home
        0x25 => one(0xff51),                               // Left
        0x26 => one(0xff52),                               // Up
        0x27 => one(0xff53),                               // Right
        0x28 => one(0xff54),                               // Down
        0x2C => one(0xff61),                               // Print Screen
        0x2D => one(0xff63),                               // Insert
        0x2E => one(0xffff),                               // Delete
        0x5B => one(0xffeb),                               // left Windows key
        0x5C => one(0xffec),                               // right Windows key
        0x5D => one(0xff67),                               // Menu
        0x6A => one(0xffaa),                               // numpad *
        0x6B => one(0xffab),                               // numpad +
        0x6D => one(0xffad),                               // numpad -
        0x6E => one(0xffae),                               // numpad .
        0x6F => one(0xffaf),                               // numpad /
        0x90 => one(0xff7f),                               // Num Lock
        0x91 => one(0xff14),                               // Scroll Lock
        0xA0 => one(0xffe1),
        0xA1 => one(0xffe2),
        0xA2 => one(0xffe3),
        0xA3 => one(0xffe4),
        0xA4 => one(0xffe9),
        0xA5 => vec![0xffea, 0xfe03],
        0xBA => one(0x3b), // ;
        0xBB => one(0x3d), // =
        0xBC => one(0x2c), // ,
        0xBD => one(0x2d), // -
        0xBE => one(0x2e), // .
        0xBF => one(0x2f), // /
        0xC0 => one(0x60), // `
        0xDB => one(0x5b), // [
        0xDC => one(0x5c), // backslash
        0xDD => one(0x5d), // ]
        0xDE => one(0x27), // '
        _ => Vec::new(),
    }
}

/// Whether the key or mouse button with Windows virtual-key code `vk` is held now. False with
/// no X display, and for the side mouse buttons, which X's pointer state does not hold.
pub fn is_down(vk: u8) -> bool {
    let button = match vk {
        0x01 => Some(0), // left
        0x04 => Some(1), // middle
        0x02 => Some(2), // right
        0x05 | 0x06 => return false,
        _ => None,
    };
    if let Some(b) = button {
        return x11::buttons_down().is_some_and(|held| held[b]);
    }
    let syms = keysyms(vk);
    !syms.is_empty() && x11::any_key_down(&syms).unwrap_or(false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keys_map_to_the_keysyms_x_types() {
        assert_eq!(keysyms(b'R'), vec![0x72, 0x52]);
        assert_eq!(keysyms(0x70), vec![0xffbe]); // F1
        assert_eq!(keysyms(0x87), vec![0xffd5]); // F24
        assert_eq!(keysyms(0x11), vec![0xffe3, 0xffe4]);
        assert!(keysyms(0xFF).is_empty());
    }
}
