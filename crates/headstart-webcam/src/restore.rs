// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The camera settings a session found, kept on disk while it runs. UVC settings stay on
//! the camera for every app, and a session that dies without its drop (release builds
//! abort on a panic, or the process is killed) would leave the camera on the session's
//! manual exposure and held focus. The settings are written here before the session first
//! changes one, and the next open of that camera puts them back.

use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

/// Which of the camera's control interfaces a setting belongs to.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Control {
    /// IAMCameraControl: exposure, focus.
    Camera,
    /// IAMVideoProcAmp: gain.
    Amp,
    /// IKsControl's camera control set: auto exposure priority.
    Ks,
}

impl std::fmt::Display for Control {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Control::Camera => "camera controls (exposure, focus)",
            Control::Amp => "picture controls (gain)",
            Control::Ks => "driver controls (auto exposure priority)",
        })
    }
}

/// One control's value and flags as the session found them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct Saved {
    pub control: Control,
    pub prop: i32,
    pub value: i32,
    pub flags: i32,
}

#[derive(Serialize, Deserialize)]
struct Record {
    camera: String,
    settings: Vec<Saved>,
}

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("{path}: {source}")]
    Io { path: PathBuf, source: std::io::Error },
    #[error("{path} is not a camera settings record: {source}")]
    Parse { path: PathBuf, source: serde_json::Error },
    #[error("{path} holds the settings of camera {found}, not {expected}")]
    OtherCamera { path: PathBuf, found: String, expected: String },
}

/// The record for one camera, in a file named after its id.
pub struct Journal {
    path: PathBuf,
    camera: String,
}

/// FNV-1a over the id: a stable file name for a symbolic link full of characters a file
/// name may not hold.
fn name_hash(id: &str) -> u64 {
    id.bytes().fold(0xcbf2_9ce4_8422_2325, |h, b| (h ^ b as u64).wrapping_mul(0x0000_0100_0000_01b3))
}

impl Journal {
    pub fn new(dir: &Path, camera_id: &str) -> Journal {
        Journal { path: dir.join(format!("webcam-settings-{:016x}.json", name_hash(camera_id))), camera: camera_id.to_string() }
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    /// The settings a session before this one changed and did not put back, if one did.
    pub fn left_behind(&self) -> Result<Option<Vec<Saved>>, Error> {
        let text = match std::fs::read_to_string(&self.path) {
            Ok(t) => t,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
            Err(source) => return Err(Error::Io { path: self.path.clone(), source }),
        };
        let record: Record = serde_json::from_str(&text).map_err(|source| Error::Parse { path: self.path.clone(), source })?;
        if record.camera != self.camera {
            return Err(Error::OtherCamera { path: self.path.clone(), found: record.camera, expected: self.camera.clone() });
        }
        Ok(Some(record.settings))
    }

    /// Records `settings` as the ones to put back. Written whole to a file beside it and
    /// moved over it, so a crash mid-write leaves the last record.
    pub fn write(&self, settings: &[Saved]) -> Result<(), Error> {
        let dir = self.path.parent().expect("the record has a folder");
        std::fs::create_dir_all(dir).map_err(|source| Error::Io { path: dir.to_path_buf(), source })?;
        let text = serde_json::to_string_pretty(&Record { camera: self.camera.clone(), settings: settings.to_vec() }).expect("a record serializes");
        let tmp = self.path.with_extension("json.tmp");
        let io = |source| Error::Io { path: tmp.clone(), source };
        let mut file = std::fs::File::create(&tmp).map_err(io)?;
        std::io::Write::write_all(&mut file, text.as_bytes()).map_err(io)?;
        // On the disk before the rename, so a power cut leaves the old record or the new
        // one, not an empty file.
        file.sync_all().map_err(io)?;
        drop(file);
        std::fs::rename(&tmp, &self.path).map_err(|source| Error::Io { path: self.path.clone(), source })
    }

    /// Forgets the record once its settings are back on the camera.
    pub fn clear(&self) -> Result<(), Error> {
        match std::fs::remove_file(&self.path) {
            Ok(()) => Ok(()),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
            Err(source) => Err(Error::Io { path: self.path.clone(), source }),
        }
    }
}
