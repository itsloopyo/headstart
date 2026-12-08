// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The files Headstart's editors write from nothing, held byte for byte to checked-in fixtures
//! that the native backend's tests load through config::LoadAt, so what Headstart writes is
//! pinned to what the backends read.

use std::path::Path;

use headstart_core::prefs::codec::{AimMode, Binding, HotkeyKey};
use headstart_core::prefs::defaults::{new_defaults, DefaultsChange, GlobalValue};
use headstart_core::prefs::game::{edit_game, GameChange};
use headstart_core::prefs::keys::KEYS;

fn fixture(name: &str) -> Vec<u8> {
    let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures").join(name);
    std::fs::read(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
}

fn text(bytes: &[u8]) -> String {
    String::from_utf8(bytes.to_vec()).unwrap()
}

#[test]
fn the_game_file_headstart_writes_from_nothing_is_the_fixture() {
    let f9 = KEYS.iter().position(|k| k.name == "F9").unwrap();
    let written = edit_game(
        None,
        &[
            GameChange::Set { id: "UdpPort", value: GlobalValue::Int(50123) },
            GameChange::AimMode(AimMode::StockSights),
            GameChange::Set { id: "PositionLimitX", value: GlobalValue::Float(0.25) },
            GameChange::Set {
                id: "ToggleKey",
                value: GlobalValue::Hotkeys(vec![Binding { modifiers: 0, key: HotkeyKey::Named(f9) }]),
            },
            GameChange::Set { id: "LightMultiplier", value: GlobalValue::Float(2.0) },
        ],
    )
    .unwrap();
    assert_eq!(text(&written), text(&fixture("game-options.ini")));
}

#[test]
fn the_defaults_ini_headstart_writes_from_nothing_is_the_fixture() {
    let written = new_defaults(&[
        DefaultsChange::AimMode(AimMode::FreeLookMarker),
        DefaultsChange::Set { id: "RemoteSmoothing", value: GlobalValue::Float(0.3) },
    ])
    .unwrap();
    assert_eq!(text(&written), text(&fixture("defaults-options.ini")));
}
