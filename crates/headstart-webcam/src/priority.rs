// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The threads this crate starts for a frame run above normal priority. At normal priority
//! they queue behind the game on a busy machine, the frame finishes late, and as each pose
//! goes out the moment it exists (see `broadcast`), the game sees that lateness as judder.
//! Media Foundation's own threads are not ours and keep theirs. The app
//! raises its process's priority class while a session runs, which lifts the threads in
//! its process above a game's.

#[cfg(windows)]
use windows::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_ABOVE_NORMAL, THREAD_PRIORITY_BELOW_NORMAL};

#[cfg(windows)]
pub fn raise_current_thread() {
    unsafe { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL) }.expect("raising a webcam thread's priority");
}

/// The camera tilt thread goes behind the session's own threads. Not into background mode,
/// which would put it behind the game too: starved there while it holds a lock the frame
/// threads share (the heap's), it would hold them up until Windows lifts it some seconds on.
#[cfg(windows)]
pub fn lower_current_thread() {
    unsafe { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) }.expect("lowering the camera tilt thread's priority");
}

/// On Linux a thread is raised by a lower nice value, which an unprivileged process may not
/// take (without CAP_SYS_NICE or an RLIMIT_NICE that allows it); then the thread keeps its own.
#[cfg(target_os = "linux")]
pub fn raise_current_thread() {
    set_nice(-5);
}

#[cfg(target_os = "linux")]
pub fn lower_current_thread() {
    set_nice(5);
}

/// Sets this thread's nice value: Linux keeps one per thread, named by its thread id.
#[cfg(target_os = "linux")]
fn set_nice(nice: i32) {
    // SAFETY: plain system calls on this thread's own id.
    unsafe {
        let tid = libc::syscall(libc::SYS_gettid) as libc::id_t;
        libc::setpriority(libc::PRIO_PROCESS, tid, nice);
    }
}
