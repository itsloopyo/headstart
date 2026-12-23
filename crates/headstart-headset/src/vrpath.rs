// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Where SteamVR is, from the file it records that in, and whether it runs.

use std::io::ErrorKind;
use std::path::{Path, PathBuf};

use headstart_core::process;
use serde_json::Value;

/// SteamVR's record of itself in this PC's local app data folder. `VR_PATHREG_OVERRIDE` names
/// another, as it does for SteamVR's own client.
pub fn file_in(local_app_data: &Path) -> PathBuf {
    match std::env::var_os("VR_PATHREG_OVERRIDE") {
        Some(other) if !other.is_empty() => other.into(),
        _ => local_app_data.join("openvr").join("openvrpaths.vrpath"),
    }
}

/// The folder of the SteamVR `file` records: the first of its `runtime` folders that is there.
/// None while SteamVR is not installed.
pub fn runtime(file: &Path) -> Result<Option<PathBuf>, String> {
    let text = match std::fs::read_to_string(file) {
        Ok(text) => text,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(format!("reading {}: {e}", file.display())),
    };
    let folders = folders(&text).map_err(|e| format!("reading {}: {e}", file.display()))?;
    Ok(folders.into_iter().find(|f| f.is_dir()))
}

/// Whether SteamVR runs: its server is among this PC's programs. Asks nothing of SteamVR.
pub fn server_runs() -> Result<bool, String> {
    let programs = process::list_all().map_err(|e| e.to_string())?;
    Ok(programs.iter().any(|(_, name)| name.eq_ignore_ascii_case("vrserver.exe")))
}

fn folders(text: &str) -> Result<Vec<PathBuf>, String> {
    let read: Value = serde_json::from_str(text.trim_start_matches('\u{feff}')).map_err(|e| e.to_string())?;
    let Some(runtime) = read.get("runtime") else { return Ok(Vec::new()) };
    let listed = runtime.as_array().ok_or("its runtime is not a list")?;
    listed.iter().map(|f| f.as_str().map(PathBuf::from).ok_or_else(|| format!("a runtime folder is not text: {f}"))).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn folder(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("headstart-vrpath-{}-{name}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn written(dir: &Path, text: &str) -> PathBuf {
        let file = dir.join("openvrpaths.vrpath");
        std::fs::write(&file, text).unwrap();
        file
    }

    #[test]
    fn a_folder_reads_with_the_backslashes_and_the_layout_steamvr_writes() {
        let text = "{\n\t\"config\" : \n\t[\n\t\t\"c:\\\\program files (x86)\\\\steam\\\\config\"\n\t],\n\t\"jsonid\" : \"vrpathreg\",\n\t\"runtime\" : \n\t[\n\t\t\"C:\\\\Program Files (x86)\\\\Steam\\\\steamapps\\\\common\\\\SteamVR\"\n\t],\n\t\"version\" : 1\n}";
        assert_eq!(folders(text).unwrap(), [PathBuf::from(r"C:\Program Files (x86)\Steam\steamapps\common\SteamVR")]);
    }

    #[test]
    fn the_first_runtime_that_is_there_is_taken_past_a_byte_order_mark() {
        let dir = folder("several");
        let (second, third) = (dir.join("second"), dir.join("third"));
        std::fs::create_dir_all(&second).unwrap();
        std::fs::create_dir_all(&third).unwrap();
        let listed = serde_json::json!({ "runtime": [dir.join("gone"), second, third] });
        let file = written(&dir, &format!("\u{feff}{listed}"));
        assert_eq!(runtime(&file).unwrap(), Some(second));
    }

    #[test]
    fn no_file_no_runtime_and_a_runtime_that_is_gone_are_steamvr_not_installed() {
        let dir = folder("none");
        assert_eq!(runtime(&dir.join("missing.vrpath")).unwrap(), None);
        assert_eq!(runtime(&written(&dir, "{}")).unwrap(), None);
        assert_eq!(runtime(&written(&dir, r#"{"runtime":[]}"#)).unwrap(), None);
        let gone = serde_json::json!({ "runtime": [dir.join("gone")] });
        assert_eq!(runtime(&written(&dir, &gone.to_string())).unwrap(), None);
    }

    #[test]
    fn a_file_that_does_not_read_is_named_with_what_is_wrong() {
        let dir = folder("broken");
        for text in ["{\"runtime\"", r#"{"runtime":"C:\\SteamVR"}"#, r#"{"runtime":[7]}"#] {
            let file = written(&dir, text);
            let e = runtime(&file).unwrap_err();
            assert!(e.starts_with(&format!("reading {}: ", file.display())), "{e}");
        }
    }
}
