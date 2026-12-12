// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Windows' camera service loads this DLL, so it brings the Visual C++ runtime a PC may lack in
//! itself, and loads Windows' own DLLs and none beside it.

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() != Ok("msvc") {
        return;
    }
    for arg in ["/DEPENDENTLOADFLAG:0x800", "/NODEFAULTLIB:vcruntime.lib", "/NODEFAULTLIB:msvcrt.lib", "/DEFAULTLIB:libcmt.lib", "/DEFAULTLIB:libvcruntime.lib", "/NODEFAULTLIB:libucrt.lib", "/DEFAULTLIB:ucrt.lib"] {
        println!("cargo:rustc-link-arg-cdylib={arg}");
    }
}
