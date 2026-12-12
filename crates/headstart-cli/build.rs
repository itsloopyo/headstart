// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! With HEADSTART_CAMERA_DLL (`pixi run build-cli` on Windows), this headstart-cli can set
//! HeadStart Camera up, from that DLL and no other.

use std::path::{Path, PathBuf};

#[path = "../headstart-camera/src/image_digest.rs"]
mod image_digest;

fn main() {
    const DLL: &str = "HEADSTART_CAMERA_DLL";
    println!("cargo:rerun-if-env-changed={DLL}");
    println!("cargo:rerun-if-changed=../headstart-camera/src/image_digest.rs");
    let Ok(dll) = std::env::var(DLL) else { return };
    let dll: PathBuf = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").join(dll);
    println!("cargo:rerun-if-changed={}", dll.display());
    let file = std::fs::read(&dll).unwrap_or_else(|e| panic!("{DLL}: reading {}: {e}", dll.display()));
    let digest = image_digest::image_digest(&file).unwrap_or_else(|| panic!("{DLL}: {} is not a DLL", dll.display()));
    println!("cargo:rustc-env=HEADSTART_CAMERA_DLL_DIGEST={}", digest.map(|b| format!("{b:02x}")).concat());

    // It runs as administrator from a folder the player can write, so it loads Windows' own DLLs
    // and none beside it, and needs no Visual C++ runtime a PC may lack. With a manifest of its own,
    // Windows follows no headstart-cli.exe.manifest or headstart-cli.exe.local put beside it.
    for arg in ["/MANIFEST:EMBED", "/MANIFESTUAC:level='asInvoker' uiAccess='false'", "/DEPENDENTLOADFLAG:0x800", "/NODEFAULTLIB:vcruntime.lib", "/NODEFAULTLIB:msvcrt.lib", "/DEFAULTLIB:libcmt.lib", "/DEFAULTLIB:libvcruntime.lib", "/NODEFAULTLIB:libucrt.lib", "/DEFAULTLIB:ucrt.lib"] {
        println!("cargo:rustc-link-arg-bins={arg}");
    }
}
