// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! ONNX Runtime and the models loaded from a folder no one ANSI code page but UTF-8 spells. A test
//! file of its own: a process loads ONNX Runtime once.

use std::path::{Path, PathBuf};

use headshot_ort::{Files, FrameNets, LaneNets};

#[allow(dead_code)]
mod common;

fn copy_folder(from: &Path, to: &Path) {
    std::fs::create_dir_all(to).unwrap();
    for e in std::fs::read_dir(from).unwrap() {
        let e = e.unwrap();
        if e.file_type().unwrap().is_dir() {
            copy_folder(&e.path(), &to.join(e.file_name()));
        } else {
            std::fs::copy(e.path(), to.join(e.file_name())).unwrap();
        }
    }
}

#[test]
fn loads_onnx_runtime_and_the_models_from_a_mixed_script_folder() {
    // Not a temporary folder: a loaded DLL cannot be deleted, so each run would leave one behind.
    let dir = PathBuf::from(env!("CARGO_TARGET_TMPDIR")).join("游戏 игра ゲーム 게임 เกม ığİ");
    let shipped = common::files();
    copy_folder(shipped.onnxruntime.parent().unwrap(), &dir.join("onnxruntime"));
    copy_folder(&shipped.models, &dir.join("models"));
    let files = Files { onnxruntime: dir.join("onnxruntime").join(shipped.onnxruntime.file_name().unwrap()), models: dir.join("models") };
    FrameNets::load(&files).unwrap();
    LaneNets::load(&files).unwrap();
}
