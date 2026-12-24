// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Links this crate's own tests as Tauri links headstart.exe: with the Visual C++ runtime in them,
//! which openxr-loader.cmake builds the OpenXR loader for.

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() != Ok("msvc") {
        return;
    }
    for arg in ["/NODEFAULTLIB:vcruntime.lib", "/NODEFAULTLIB:msvcrt.lib", "/DEFAULTLIB:libcmt.lib", "/DEFAULTLIB:libvcruntime.lib", "/NODEFAULTLIB:libucrt.lib", "/DEFAULTLIB:ucrt.lib"] {
        println!("cargo:rustc-link-arg={arg}");
    }
}
