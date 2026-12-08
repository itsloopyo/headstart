// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

fn main() {
    // What an update asks the new Headstart before it takes this one's place: answering means
    // every library it links to is here (headstart-core's update_linux.rs).
    #[cfg(target_os = "linux")]
    if std::env::args().nth(1).as_deref() == Some("--version") {
        println!("{}", env!("CARGO_PKG_VERSION"));
        return;
    }
    // WebKitGTK's DMA-BUF renderer aborts at start on some NVIDIA drivers ("Could not create GBM
    // EGL display", 580.173.02). Set here, before any thread, for WebKit's processes to inherit.
    #[cfg(target_os = "linux")]
    if std::path::Path::new("/dev/nvidiactl").exists() && std::env::var_os("WEBKIT_DISABLE_DMABUF_RENDERER").is_none() {
        std::env::set_var("WEBKIT_DISABLE_DMABUF_RENDERER", "1");
    }
    // Microsoft's ONNX Runtime sends telemetry unless told not to. headshot-ort sets this too, but
    // only once there are threads that may be reading the environment.
    #[cfg(target_os = "linux")]
    std::env::set_var("ORT_DISABLE_TELEMETRY", "1");
    headstart_lib::run();
}
