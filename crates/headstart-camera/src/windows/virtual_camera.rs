// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use windows::Win32::Foundation::{FreeLibrary, E_NOTIMPL};
use windows::Win32::Media::MediaFoundation::{
    IMFVirtualCamera, MFVirtualCameraAccess_CurrentUser, MFVirtualCameraLifetime_Session, MFVirtualCameraType_SoftwareCameraSource,
};
use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryExW, LOAD_LIBRARY_SEARCH_SYSTEM32};
use windows_core::{s, w, Interface, GUID, HRESULT, HSTRING, PCWSTR};

use super::{SOURCE, SOURCE_PIPE, SOURCE_RATE, SOURCE_SIZE};
use crate::wire::Shape;
use crate::NAME;

type Create = unsafe extern "system" fn(i32, i32, i32, PCWSTR, PCWSTR, *const GUID, u32, *mut *mut core::ffi::c_void) -> HRESULT;

/// MFCreateVirtualCamera, or None before Windows 11, whose mfsensorgroup.dll has none. Looked up
/// rather than linked to, as Windows 10 would not start a program linked to it.
fn create_function() -> Option<Create> {
    // SAFETY: a system DLL, which stays loaded where it has the function, and the type
    // mfvirtualcamera.h gives it.
    unsafe {
        let dll = LoadLibraryExW(w!("mfsensorgroup.dll"), None, LOAD_LIBRARY_SEARCH_SYSTEM32).ok()?;
        match GetProcAddress(dll, s!("MFCreateVirtualCamera")) {
            Some(f) => Some(std::mem::transmute::<unsafe extern "system" fn() -> isize, Create>(f)),
            None => {
                let _ = FreeLibrary(dll);
                None
            }
        }
    }
}

/// The camera, on Windows' list for as long as this lives.
pub struct VirtualCamera {
    camera: IMFVirtualCamera,
    removed: bool,
}

impl VirtualCamera {
    /// Whether this Windows has virtual cameras.
    pub fn supported() -> bool {
        create_function().is_some()
    }

    /// Has Windows list the camera, whose source reads `pipe`. Call with Media Foundation started.
    pub fn start(shape: Shape, pipe: &str) -> windows_core::Result<VirtualCamera> {
        let create = create_function().ok_or(E_NOTIMPL)?;
        let pair = |a: u32, b: u32| u64::from(a) << 32 | u64::from(b);
        let (name, source) = (HSTRING::from(NAME), HSTRING::from(format!("{{{SOURCE:?}}}")));
        let mut raw = std::ptr::null_mut();
        // SAFETY: the strings live through the calls, the first of which writes one interface pointer.
        unsafe {
            create(
                MFVirtualCameraType_SoftwareCameraSource.0,
                MFVirtualCameraLifetime_Session.0,
                MFVirtualCameraAccess_CurrentUser.0,
                PCWSTR(name.as_ptr()),
                PCWSTR(source.as_ptr()),
                std::ptr::null(),
                0,
                &mut raw,
            )
            .ok()?;
            let camera = VirtualCamera { camera: IMFVirtualCamera::from_raw(raw), removed: false };
            camera.camera.SetString(&SOURCE_PIPE, &HSTRING::from(pipe))?;
            camera.camera.SetUINT64(&SOURCE_SIZE, pair(shape.width, shape.height))?;
            camera.camera.SetUINT64(&SOURCE_RATE, pair(shape.fps.0, shape.fps.1))?;
            camera.camera.Start(None)?;
            Ok(camera)
        }
    }

    /// Takes the camera off the list.
    pub fn remove(mut self) -> windows_core::Result<()> {
        self.take_off()
    }

    fn take_off(&mut self) -> windows_core::Result<()> {
        if std::mem::replace(&mut self.removed, true) {
            return Ok(());
        }
        // SAFETY: calls on the interface this holds.
        unsafe { self.camera.Remove().and(self.camera.Shutdown()) }
    }
}

impl Drop for VirtualCamera {
    fn drop(&mut self) {
        // (A camera never started has nothing to take off, and says so.)
        let _ = self.take_off();
    }
}
