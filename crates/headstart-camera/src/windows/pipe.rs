// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart's end of the frames' pipe. One reader at a time, one way, and only the camera
//! service may connect: not the user's other programs, nor anyone on the network.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;

use windows::Win32::Foundation::{CloseHandle, LocalFree, ERROR_IO_PENDING, ERROR_NO_DATA, ERROR_PIPE_CONNECTED, HANDLE, HLOCAL, WAIT_OBJECT_0, WAIT_TIMEOUT};
use windows::Win32::Security::Authorization::{ConvertStringSecurityDescriptorToSecurityDescriptorW, SDDL_REVISION_1};
use windows::Win32::Security::Cryptography::{BCryptGenRandom, BCRYPT_USE_SYSTEM_PREFERRED_RNG};
use windows::Win32::Security::{PSECURITY_DESCRIPTOR, SECURITY_ATTRIBUTES};
use windows::Win32::Storage::FileSystem::{WriteFile, FILE_FLAG_FIRST_PIPE_INSTANCE, FILE_FLAG_OVERLAPPED, PIPE_ACCESS_OUTBOUND};
use windows::Win32::System::Pipes::{ConnectNamedPipe, CreateNamedPipeW, DisconnectNamedPipe, PIPE_REJECT_REMOTE_CLIENTS, PIPE_TYPE_BYTE};
use windows::Win32::System::Threading::{CreateEventW, ResetEvent, SetEvent, WaitForMultipleObjects};
use windows::Win32::System::IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED};
use windows_core::HSTRING;

use crate::tap::Tap;
use crate::wire::{self, Shape};

/// Reading for the FrameServer service's own SID (`sc showsid FrameServer`), and nothing for
/// anyone else. What made the pipe already holds it open.
pub const FOR_THE_CAMERA_SERVICE: &str = "D:P(A;;0x00120089;;;S-1-5-80-3915894004-2104103821-3047269622-1811662266-774708259)";

/// A viewer that takes nothing for this long is let go, and may connect again.
const STUCK: Duration = Duration::from_secs(5);
const FRAME_WAIT: Duration = Duration::from_millis(100);

struct Handle(HANDLE);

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

struct Descriptor(PSECURITY_DESCRIPTOR);

impl Drop for Descriptor {
    fn drop(&mut self) {
        // SAFETY: ConvertStringSecurityDescriptorToSecurityDescriptorW's memory is LocalFree's.
        unsafe { LocalFree(Some(HLOCAL(self.0 .0))) };
    }
}

enum Done {
    Ok(u32),
    Stopped,
    Stuck,
}

/// The pipe, with no one reading it yet.
pub struct Server {
    pipe: Handle,
    done: Handle,
    stop: Arc<Stop>,
    pub name: String,
    shape: Shape,
}

/// Ends [`Server::serve`] from another thread.
pub struct Stop {
    event: Handle,
    set: AtomicBool,
}

impl Stop {
    pub fn set(&self) {
        self.set.store(true, Ordering::Release);
        // SAFETY: an event this holds.
        unsafe { SetEvent(self.event.0) }.expect("setting the shared camera's stop event");
    }

    pub fn is_set(&self) -> bool {
        self.set.load(Ordering::Acquire)
    }
}

impl Server {
    /// `who` may read it, as a security descriptor in SDDL.
    pub fn new(shape: Shape, who: &str) -> windows_core::Result<Server> {
        let mut random = [0; 16];
        // SAFETY: fills the array.
        unsafe { BCryptGenRandom(None, &mut random, BCRYPT_USE_SYSTEM_PREFERRED_RNG) }.ok()?;
        let name = wire::pipe_name(random);
        let mut descriptor = PSECURITY_DESCRIPTOR::default();
        // SAFETY: writes one pointer, freed by Descriptor.
        unsafe { ConvertStringSecurityDescriptorToSecurityDescriptorW(&HSTRING::from(who), SDDL_REVISION_1, &mut descriptor, None)? };
        let descriptor = Descriptor(descriptor);
        let attributes =
            SECURITY_ATTRIBUTES { nLength: size_of::<SECURITY_ATTRIBUTES>() as u32, lpSecurityDescriptor: descriptor.0 .0, bInheritHandle: false.into() };
        // SAFETY: the name and the attributes live through the call.
        let pipe = unsafe {
            CreateNamedPipeW(
                &HSTRING::from(name.as_str()),
                PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS,
                1,
                64 * 1024,
                0,
                0,
                Some(&attributes),
            )
        };
        if pipe.is_invalid() {
            return Err(windows_core::Error::from_thread());
        }
        let pipe = Handle(pipe);
        // SAFETY: events nothing else names, each set until it is reset.
        let event = || unsafe { CreateEventW(None, true, false, None) }.map(Handle);
        Ok(Server { pipe, done: event()?, stop: Arc::new(Stop { event: event()?, set: AtomicBool::new(false) }), name, shape })
    }

    pub fn stop(&self) -> Arc<Stop> {
        self.stop.clone()
    }

    /// Runs `start`, an operation on the pipe, to its end, or cancels it at a stop or after
    /// `timeout`.
    fn run(&self, timeout: Option<Duration>, start: impl FnOnce(*mut OVERLAPPED) -> windows_core::Result<()>) -> windows_core::Result<Done> {
        // SAFETY: the event, the OVERLAPPED and what `start` reads outlive the operation: each way
        // out below waits for it to be done.
        unsafe {
            ResetEvent(self.done.0)?;
            let mut overlapped = OVERLAPPED { hEvent: self.done.0, ..Default::default() };
            match start(&mut overlapped) {
                Err(e) if e.code() == ERROR_PIPE_CONNECTED.to_hresult() => return Ok(Done::Ok(0)),
                Err(e) if e.code() != ERROR_IO_PENDING.to_hresult() => return Err(e),
                _ => {}
            }
            let woke = WaitForMultipleObjects(&[self.stop.event.0, self.done.0], false, timeout.map_or(u32::MAX, |t| t.as_millis() as u32));
            let mut n = 0;
            if woke == WAIT_OBJECT_0 || woke == WAIT_TIMEOUT {
                // (Done already, if this fails.)
                let _ = CancelIoEx(self.pipe.0, Some(&overlapped));
                let _ = GetOverlappedResult(self.pipe.0, &overlapped, &mut n, true);
                return Ok(if woke == WAIT_TIMEOUT { Done::Stuck } else { Done::Stopped });
            }
            GetOverlappedResult(self.pipe.0, &overlapped, &mut n, true)?;
            Ok(Done::Ok(n))
        }
    }

    /// Sends `bytes` whole. False where the reader went, is stuck, or the server is to stop.
    fn send(&self, bytes: &[u8]) -> bool {
        // A byte pipe takes all of a write before it is done.
        // SAFETY: `run` returns only once the write is done with `bytes`.
        let sent = self.run(Some(STUCK), |o| unsafe { WriteFile(self.pipe.0, Some(bytes), None, Some(o)) });
        matches!(sent, Ok(Done::Ok(n)) if n as usize == bytes.len())
    }

    /// Passes the frames left in `tap` on to whoever reads the pipe, one reader after another,
    /// until it is stopped. `viewing` is told when a reader comes and goes.
    pub fn serve(&self, tap: &Tap, viewing: impl Fn(bool)) -> windows_core::Result<()> {
        let header = wire::header(&self.shape);
        let mut frame = Vec::new();
        while !self.stop.is_set() {
            // SAFETY: the pipe is this server's.
            match self.run(None, |o| unsafe { ConnectNamedPipe(self.pipe.0, Some(o)) }) {
                Ok(Done::Ok(_)) => {}
                // A reader that came and went before this got here.
                Err(e) if e.code() == ERROR_NO_DATA.to_hresult() => {
                    // SAFETY: the pipe is this server's.
                    unsafe { DisconnectNamedPipe(self.pipe.0)? };
                    continue;
                }
                Ok(_) => break,
                Err(e) => return Err(e),
            }
            tap.clear();
            tap.set_wanted(true);
            viewing(true);
            while !self.stop.is_set() {
                let Some(next) = tap.take(std::mem::take(&mut frame), FRAME_WAIT) else { continue };
                frame = next;
                if !self.send(&header) || !self.send(&frame) {
                    break;
                }
            }
            tap.set_wanted(false);
            viewing(false);
            // SAFETY: as above. It fails only when the reader is gone already.
            let _ = unsafe { DisconnectNamedPipe(self.pipe.0) };
        }
        Ok(())
    }
}
