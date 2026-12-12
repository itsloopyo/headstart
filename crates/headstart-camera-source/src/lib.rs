// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart Camera's media source. Windows' camera service (FrameServer, as LocalService) loads
//! this DLL when HeadStart asks for a virtual camera, and it passes on the frames HeadStart sends
//! down a pipe. It runs in a service every camera on the PC goes through, so it must not panic:
//! it takes nothing a program of the user's sends on trust (headstart_camera::wire), and reports
//! a failure as an HRESULT.

#![cfg(windows)]
#![deny(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod activate;
mod attributes;
mod pipe;
mod source;

use std::ffi::c_void;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Mutex, MutexGuard, PoisonError};

use windows::Win32::Foundation::{CLASS_E_CLASSNOTAVAILABLE, CLASS_E_NOAGGREGATION, E_POINTER, S_FALSE, S_OK};
use windows::Win32::System::Com::{IClassFactory, IClassFactory_Impl};
use windows_core::{implement, IUnknown, Interface, Ref, BOOL, GUID, HRESULT};

pub use headstart_camera::windows::{SOURCE, SOURCE_PIPE, SOURCE_RATE, SOURCE_SIZE};

/// Objects alive, which keep the DLL loaded.
static LIVE: AtomicUsize = AtomicUsize::new(0);

pub(crate) struct Live;

impl Live {
    pub(crate) fn new() -> Live {
        LIVE.fetch_add(1, Ordering::AcqRel);
        Live
    }
}

impl Drop for Live {
    fn drop(&mut self) {
        LIVE.fetch_sub(1, Ordering::AcqRel);
    }
}

/// A lock whose holder cannot leave its data half changed, so a poisoned one is still good.
pub(crate) fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

#[implement(IClassFactory)]
struct Factory {
    _live: Live,
}

impl IClassFactory_Impl for Factory_Impl {
    fn CreateInstance(&self, outer: Ref<IUnknown>, iid: *const GUID, object: *mut *mut c_void) -> windows_core::Result<()> {
        if iid.is_null() || object.is_null() {
            return Err(E_POINTER.into());
        }
        // SAFETY: checked not null; COM gives a place for one pointer.
        unsafe { *object = std::ptr::null_mut() };
        if outer.is_some() {
            return Err(CLASS_E_NOAGGREGATION.into());
        }
        // SAFETY: as above.
        unsafe { activate::activator()?.query(iid, object).ok() }
    }

    fn LockServer(&self, lock: BOOL) -> windows_core::Result<()> {
        if lock.as_bool() {
            LIVE.fetch_add(1, Ordering::AcqRel);
        } else {
            LIVE.fetch_sub(1, Ordering::AcqRel);
        }
        Ok(())
    }
}

/// # Safety
/// COM calls it with a CLSID, an IID and a place for one pointer.
#[no_mangle]
pub unsafe extern "system" fn DllGetClassObject(clsid: *const GUID, iid: *const GUID, object: *mut *mut c_void) -> HRESULT {
    if clsid.is_null() || iid.is_null() || object.is_null() {
        return E_POINTER;
    }
    // SAFETY: checked not null.
    unsafe {
        *object = std::ptr::null_mut();
        if *clsid != SOURCE {
            return CLASS_E_CLASSNOTAVAILABLE;
        }
        IUnknown::from(Factory { _live: Live::new() }).query(iid, object)
    }
}

#[no_mangle]
pub extern "system" fn DllCanUnloadNow() -> HRESULT {
    if LIVE.load(Ordering::Acquire) == 0 {
        S_OK
    } else {
        S_FALSE
    }
}
