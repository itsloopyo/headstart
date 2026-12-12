// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the camera service makes the source through: an activation object, whose attributes are
//! those HeadStart set on its virtual camera.

use std::ffi::c_void;
use std::sync::Mutex;

use headstart_camera::wire::{self, Shape};
use windows::Win32::Foundation::{E_INVALIDARG, E_POINTER};
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows_core::{implement, IUnknown, Interface, Ref, BOOL, GUID, PCWSTR, PWSTR};

use crate::attributes::forward_attributes;
use crate::source;
use crate::{lock, Live, SOURCE_PIPE, SOURCE_RATE, SOURCE_SIZE};

pub(crate) fn activator() -> windows_core::Result<IMFActivate> {
    let mut store = None;
    // SAFETY: writes one interface pointer.
    unsafe { MFCreateAttributes(&mut store, 4)? };
    let store = store.ok_or(E_POINTER)?;
    Ok(Activator { store, made: Mutex::new(None), _live: Live::new() }.into())
}

#[implement(IMFActivate)]
struct Activator {
    store: IMFAttributes,
    made: Mutex<Option<IMFMediaSourceEx>>,
    _live: Live,
}

forward_attributes!(Activator_Impl);

/// What HeadStart asked for, checked.
fn asked(store: &IMFAttributes) -> windows_core::Result<(Shape, String)> {
    let mut buffer = [0u16; wire::PIPE_NAME_LEN + 1];
    let mut len = 0;
    // SAFETY: reads into a buffer of the length the call is given; a longer name is an error.
    let (size, rate) = unsafe {
        store.GetString(&SOURCE_PIPE, &mut buffer, Some(&mut len))?;
        (store.GetUINT64(&SOURCE_SIZE)?, store.GetUINT64(&SOURCE_RATE)?)
    };
    let name = String::from_utf16(buffer.get(..len as usize).ok_or(E_INVALIDARG)?).map_err(|_| E_INVALIDARG)?;
    wire::check_pipe_name(&name).map_err(|_| E_INVALIDARG)?;
    let halves = |v: u64| ((v >> 32) as u32, v as u32);
    let (width, height) = halves(size);
    let shape = Shape::new(width, height, halves(rate)).map_err(|_| E_INVALIDARG)?;
    Ok((shape, name))
}

impl IMFActivate_Impl for Activator_Impl {
    fn ActivateObject(&self, riid: *const GUID, object: *mut *mut c_void) -> windows_core::Result<()> {
        if riid.is_null() || object.is_null() {
            return Err(E_POINTER.into());
        }
        // SAFETY: checked not null.
        unsafe { *object = std::ptr::null_mut() };
        let mut made = lock(&self.made);
        let source = match made.as_ref() {
            Some(source) => source.clone(),
            None => {
                let (shape, pipe) = asked(&self.store)?;
                let source = source::create(shape, pipe)?;
                *made = Some(source.clone());
                source
            }
        };
        // SAFETY: as above.
        unsafe { source.query(riid, object).ok() }
    }

    fn ShutdownObject(&self) -> windows_core::Result<()> {
        match lock(&self.made).take() {
            // SAFETY: a call on an interface this holds.
            Some(source) => unsafe { source.Shutdown() },
            None => Ok(()),
        }
    }

    fn DetachObject(&self) -> windows_core::Result<()> {
        lock(&self.made).take();
        Ok(())
    }
}
