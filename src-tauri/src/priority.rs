// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart runs at high priority class while its own webcam or a VR headset supplies the head
//! movement, or HeadStart draws the headset's frames itself, so that those threads go ahead of a
//! game that fills every core; MMCSS does not suit work as heavy as the webcam's. Only then, so the app's polling does not go ahead of
//! the game the rest of the time. Processes HeadStart starts get normal class either way.

use parking_lot::Mutex;

static PROCESS: Class = Class { holders: Mutex::new(0), set: set_high };

struct Class {
    holders: Mutex<usize>,
    set: fn(bool),
}

/// Held by each thing that needs the class. The first one raises it and the last one to go puts
/// it back.
pub struct HighPriority(&'static Class);

impl HighPriority {
    pub fn take() -> HighPriority {
        HighPriority::of(&PROCESS)
    }

    fn of(class: &'static Class) -> HighPriority {
        let mut holders = class.holders.lock();
        if *holders == 0 {
            (class.set)(true);
        }
        *holders += 1;
        HighPriority(class)
    }
}

impl Drop for HighPriority {
    fn drop(&mut self) {
        let mut holders = self.0.holders.lock();
        *holders -= 1;
        if *holders == 0 {
            (self.0.set)(false);
        }
    }
}

#[cfg(windows)]
fn set_high(high: bool) {
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, SetPriorityClass, HIGH_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS};
    let (class, name) = if high { (HIGH_PRIORITY_CLASS, "high") } else { (NORMAL_PRIORITY_CLASS, "normal") };
    // SAFETY: this process's own handle, which needs no closing.
    if unsafe { SetPriorityClass(GetCurrentProcess(), class) } == 0 {
        panic!("setting HeadStart to {name} priority class: {}", std::io::Error::last_os_error());
    }
}

/// Linux has no priority class; the webcam session's threads ask for their own nice value
/// (headstart_webcam::priority).
#[cfg(not(windows))]
fn set_high(_: bool) {}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_class_goes_back_only_when_the_last_that_needs_it_is_done() {
        static SET: Mutex<Vec<bool>> = Mutex::new(Vec::new());
        static CLASS: Class = Class { holders: Mutex::new(0), set: |high| SET.lock().push(high) };
        let webcam = HighPriority::of(&CLASS);
        let headset = HighPriority::of(&CLASS);
        assert_eq!(*SET.lock(), [true]);
        drop(webcam);
        assert_eq!(*SET.lock(), [true]);
        let webcam = HighPriority::of(&CLASS);
        drop(headset);
        assert_eq!(*SET.lock(), [true]);
        drop(webcam);
        assert_eq!(*SET.lock(), [true, false]);
        drop(HighPriority::of(&CLASS));
        assert_eq!(*SET.lock(), [true, false, true, false]);
    }
}
