// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The end of the frames' pipe the camera service reads. A frame is read whole into memory of
//! its own before anything looks at it, so the sender cannot change it afterwards.

use std::time::Duration;

use headstart_camera::wire::{self, Shape};
use windows::Win32::Foundation::{CloseHandle, ERROR_HANDLE_EOF, ERROR_IO_PENDING, E_ABORT, GENERIC_READ, HANDLE, WAIT_OBJECT_0, WAIT_TIMEOUT};
use windows::Win32::Storage::FileSystem::{CreateFileW, ReadFile, FILE_FLAG_OVERLAPPED, FILE_SHARE_NONE, OPEN_EXISTING, SECURITY_ANONYMOUS, SECURITY_SQOS_PRESENT};
use windows::Win32::System::Threading::{CreateEventW, SetEvent, WaitForMultipleObjects, WaitForSingleObject};
use windows::Win32::System::IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED};
use windows_core::HSTRING;

pub(crate) struct Handle(HANDLE);

// SAFETY: a kernel handle is the process's, not a thread's.
unsafe impl Send for Handle {}
// SAFETY: as above.
unsafe impl Sync for Handle {}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: this owns the handle.
        let _ = unsafe { CloseHandle(self.0) };
    }
}

impl Handle {
    /// An event that stays set until it is reset.
    pub(crate) fn event() -> windows_core::Result<Handle> {
        // SAFETY: makes an event nothing else names.
        unsafe { CreateEventW(None, true, false, None) }.map(Handle)
    }

    pub(crate) fn set(&self) -> windows_core::Result<()> {
        // SAFETY: an event this holds.
        unsafe { SetEvent(self.0) }
    }

    /// Whether the event is set within `timeout`.
    pub(crate) fn wait(&self, timeout: Duration) -> bool {
        // SAFETY: as above.
        unsafe { WaitForSingleObject(self.0, timeout.as_millis() as u32) == WAIT_OBJECT_0 }
    }
}

pub(crate) enum Got {
    Frame,
    /// No whole frame yet; what came so far is kept for the next call.
    Waiting,
}

pub(crate) struct Pipe {
    /// Boxed, as the kernel writes to it for as long as a read is out.
    overlapped: Box<OVERLAPPED>,
    read_done: Handle,
    /// The header, then the frame, filled up to `have`.
    incoming: Vec<u8>,
    have: usize,
    reading: bool,
    shape: Shape,
    pipe: Handle,
}

// SAFETY: OVERLAPPED's pointers are this struct's own.
unsafe impl Send for Pipe {}

impl Pipe {
    pub(crate) fn open(name: &str, shape: Shape) -> windows_core::Result<Pipe> {
        let read_done = Handle::event()?;
        // SAFETY: opens a pipe whose name wire::check_pipe_name passed. The sender may not act as
        // the service: it gets no token to impersonate.
        let pipe = unsafe {
            CreateFileW(
                &HSTRING::from(name),
                GENERIC_READ.0,
                FILE_SHARE_NONE,
                None,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS,
                None,
            )
        }
        .map(Handle)?;
        let overlapped = Box::new(OVERLAPPED { hEvent: read_done.0, ..Default::default() });
        Ok(Pipe { overlapped, read_done, incoming: vec![0; wire::HEADER_LEN + shape.frame_len()], have: 0, reading: false, shape, pipe })
    }

    /// Waits up to `timeout` for the rest of a frame and puts it in `frame`, or gives up at once
    /// when `stop` is set. An error is the end of the pipe: the sender went, or sent something
    /// that is no frame.
    pub(crate) fn read(&mut self, frame: &mut Vec<u8>, stop: &Handle, timeout: Duration) -> windows_core::Result<Got> {
        loop {
            if !self.reading {
                let rest = self.incoming.get_mut(self.have..).ok_or(E_ABORT)?;
                // SAFETY: the buffer and the OVERLAPPED live until the read is done: `drop` waits for it.
                match unsafe { ReadFile(self.pipe.0, Some(rest), None, Some(&mut *self.overlapped)) } {
                    Err(e) if e.code() != ERROR_IO_PENDING.to_hresult() => return Err(e),
                    _ => self.reading = true,
                }
            }
            // SAFETY: handles this and the caller hold.
            let woke = unsafe { WaitForMultipleObjects(&[stop.0, self.read_done.0], false, timeout.as_millis() as u32) };
            if woke == WAIT_TIMEOUT || woke == WAIT_OBJECT_0 {
                return Ok(Got::Waiting);
            }
            let mut n = 0;
            // SAFETY: the read is out, and these are its handle and OVERLAPPED.
            unsafe { GetOverlappedResult(self.pipe.0, &*self.overlapped, &mut n, true) }?;
            self.reading = false;
            if n == 0 {
                return Err(ERROR_HANDLE_EOF.into());
            }
            let before = self.have;
            self.have += n as usize;
            if before < wire::HEADER_LEN && self.have >= wire::HEADER_LEN {
                let header = self.incoming.first_chunk().ok_or(E_ABORT)?;
                wire::check_header(header, &self.shape).map_err(|e| windows_core::Error::new(E_ABORT, e.to_string()))?;
            }
            if self.have == self.incoming.len() {
                self.have = 0;
                frame.clear();
                frame.extend_from_slice(self.incoming.get(wire::HEADER_LEN..).ok_or(E_ABORT)?);
                return Ok(Got::Frame);
            }
        }
    }
}

impl Drop for Pipe {
    fn drop(&mut self) {
        if self.reading {
            let mut n = 0;
            // SAFETY: the read that is out writes into this struct until it is cancelled or done.
            unsafe {
                let _ = CancelIoEx(self.pipe.0, Some(&*self.overlapped));
                let _ = GetOverlappedResult(self.pipe.0, &*self.overlapped, &mut n, true);
            }
        }
    }
}
