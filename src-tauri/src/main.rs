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
    #[cfg(target_os = "linux")]
    if needs_dmabuf_workaround(
        std::env::var_os("WEBKIT_DISABLE_DMABUF_RENDERER").as_deref(),
        std::path::Path::new("/dev/nvidiactl").exists(),
        || std::fs::read_to_string("/sys/module/nvidia/version"),
    ) {
        std::env::set_var("WEBKIT_DISABLE_DMABUF_RENDERER", "1");
    }
    // Microsoft's ONNX Runtime sends telemetry unless told not to. headshot-ort sets this too, but
    // only once there are threads that may be reading the environment.
    #[cfg(target_os = "linux")]
    std::env::set_var("ORT_DISABLE_TELEMETRY", "1");
    headstart_lib::run();
}

#[cfg(target_os = "linux")]
fn needs_dmabuf_workaround(
    override_value: Option<&std::ffi::OsStr>,
    nvidia: bool,
    driver_version: impl FnOnce() -> std::io::Result<String>,
) -> bool {
    if !nvidia || override_value.is_some() {
        return false;
    }
    // 580.173.02 aborts creating the GBM EGL display. Forcing the workaround on
    // 620.85.02 leaves WebKitGTK 2.54.4 transparent except where the mouse moves.
    match driver_version() {
        Ok(version) => version.trim() == "580.173.02",
        Err(error) => {
            eprintln!("Could not read the NVIDIA driver version from /sys/module/nvidia/version: {error}");
            false
        }
    }
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::needs_dmabuf_workaround;
    use std::ffi::OsStr;

    #[test]
    fn only_the_driver_with_the_gbm_startup_failure_disables_dmabuf() {
        assert!(needs_dmabuf_workaround(None, true, || Ok("580.173.02\n".into())));
        assert!(!needs_dmabuf_workaround(None, true, || Ok("580.173.03\n".into())));
        assert!(!needs_dmabuf_workaround(None, true, || Ok("620.85.02\n".into())));
        assert!(!needs_dmabuf_workaround(None, true, || Err(std::io::ErrorKind::NotFound.into())));
    }

    #[test]
    fn skip_driver_detection_without_nvidia_or_with_an_explicit_setting() {
        assert!(!needs_dmabuf_workaround(None, false, || unreachable!()));
        for value in ["0", "1", ""] {
            assert!(!needs_dmabuf_workaround(Some(OsStr::new(value)), true, || unreachable!()));
        }
    }
}
