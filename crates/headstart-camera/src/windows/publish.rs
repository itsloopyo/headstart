// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use std::sync::{Arc, Mutex};

use windows::Win32::Foundation::{E_ACCESSDENIED, REGDB_E_CLASSNOTREG};
use windows::Win32::Media::MediaFoundation::{MFShutdown, MFStartup, MFSTARTUP_FULL, MF_VERSION};
use windows::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_MULTITHREADED};

use super::pipe::{Server, Stop, FOR_THE_CAMERA_SERVICE};
use super::virtual_camera::VirtualCamera;
use super::{setup, Frame};
use crate::share::{Report, State, Why};
use crate::tap::Tap;
use crate::wire::Shape;

/// Ends [`publish`], whether or not it has its pipe yet.
#[derive(Clone, Default)]
pub struct Stopper(Arc<Mutex<Asked>>);

#[derive(Default)]
struct Asked {
    stop: bool,
    server: Option<Arc<Stop>>,
}

impl Stopper {
    pub fn stop(&self) {
        let mut asked = self.0.lock().expect("the shared camera's stop");
        asked.stop = true;
        if let Some(server) = &asked.server {
            server.set();
        }
    }

    /// Has `server` stop when this does.
    fn pass_to(&self, server: Arc<Stop>) {
        let mut asked = self.0.lock().expect("the shared camera's stop");
        if asked.stop {
            server.set();
        }
        asked.server = Some(server);
    }
}

/// Media Foundation, for this thread.
struct MediaFoundation;

impl MediaFoundation {
    fn start() -> windows_core::Result<MediaFoundation> {
        // SAFETY: each is undone in the drop, or here where the second fails.
        unsafe {
            CoInitializeEx(None, COINIT_MULTITHREADED).ok()?;
            if let Err(e) = MFStartup(MF_VERSION, MFSTARTUP_FULL) {
                CoUninitialize();
                return Err(e);
            }
        }
        Ok(MediaFoundation)
    }
}

impl Drop for MediaFoundation {
    fn drop(&mut self) {
        // SAFETY: undoes what `start` did, on the same thread.
        unsafe {
            let _ = MFShutdown();
            CoUninitialize();
        }
    }
}

impl From<windows_core::Error> for Why {
    fn from(e: windows_core::Error) -> Why {
        match e.code() {
            REGDB_E_CLASSNOTREG => Why::NotSetUp,
            E_ACCESSDENIED => Why::Denied(e.to_string()),
            _ => Why::Other(e.to_string()),
        }
    }
}

/// Lists the camera and passes the frames left in `tap` to the app that shows it, until `stop`.
pub fn publish(shape: Shape, tap: &Tap<Frame>, stop: &Stopper, report: &Report) -> Result<(), Why> {
    if !VirtualCamera::supported() {
        return Err(Why::OldWindows);
    }
    // An earlier HeadStart's may not read what this one sends.
    if setup::check()? != setup::Setup::Ready {
        return Err(Why::NotSetUp);
    }
    let _mf = MediaFoundation::start()?;
    let server = Server::new(shape, FOR_THE_CAMERA_SERVICE)?;
    stop.pass_to(server.stop());
    let camera = VirtualCamera::start(shape, &server.name)?;
    report.is(State::Ready);
    let served = server.serve(tap, |viewing| report.is(if viewing { State::Viewing } else { State::Ready }));
    let dropped = tap.dropped();
    if dropped > 0 {
        report.say(&format!("HeadStart Camera left out {dropped} frames its viewers were too slow for"));
    }
    // Both, whatever the first came to: a camera left listed shows nothing.
    let removed = camera.remove();
    Ok(served.and(removed)?)
}
