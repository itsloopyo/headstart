// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! SteamVR through the client library it installs, `vrclient_x64.dll`. The numbers, the layouts
//! and the order of the functions below are those of OpenVR SDK 2.5.1's `openvr.h` and
//! `ivrclientcore.h` (Copyright (c) 2015, Valve Corporation; THIRD-PARTY-NOTICES.md).

use std::ffi::{c_char, c_void, CStr};
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::ptr::null_mut;

use windows_sys::Win32::Foundation::{FreeLibrary, HMODULE};
use windows_sys::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryExW, LOAD_WITH_ALTERED_SEARCH_PATH};

use crate::head::Matrix;
use crate::picture::Picture;
use crate::screen::{Event, Link, Refused, SteamVr, DISTANCE, WIDTH};
use crate::vrpath;

const CORE_VERSION: &CStr = c"IVRClientCore_003";
const OVERLAY_TABLE: &CStr = c"FnTable:IVROverlay_027";
const SYSTEM_TABLE: &CStr = c"FnTable:IVRSystem_022";
const CHAPERONE_TABLE: &CStr = c"FnTable:IVRChaperone_004";

/// VRApplication_Background: joins a SteamVR that runs, never starts it, and does not keep it
/// running.
const BACKGROUND_APP: i32 = 3;
const INIT_SHUTTING_DOWN: i32 = 119;
const INIT_NO_SERVER_FOR_BACKGROUND_APP: i32 = 121;

const SCREEN_KEY: &CStr = c"itsloopyo.headstart.screen";
const SCREEN_NAME: &CStr = c"HeadStart";
/// The left half of the picture goes to the left eye and the right half to the right.
const FLAG_SIDE_BY_SIDE_PARALLEL: u32 = 1 << 10;
const FLAG_IGNORE_TEXTURE_ALPHA: u32 = 1 << 22;
const TEXTURE_DXGI_SHARED_HANDLE: i32 = 5;
const COLOR_SPACE_GAMMA: i32 = 1;

const SEATED: i32 = 0;
const EVENT_QUIT: u32 = 700;
const EVENT_SEATED_ZERO_POSE_RESET: u32 = 804;

/// Where each function is in its table, counted from 0.
mod slot {
    pub mod overlay {
        pub const CREATE: usize = 1;
        pub const DESTROY: usize = 2;
        pub const ERROR_NAME: usize = 7;
        pub const SET_FLAG: usize = 10;
        pub const SET_TEXEL_ASPECT: usize = 17;
        pub const SET_WIDTH: usize = 21;
        pub const SET_TRANSFORM_ABSOLUTE: usize = 32;
        pub const SHOW: usize = 41;
        pub const HIDE: usize = 42;
        pub const TRANSFORM_FOR_COORDINATES: usize = 44;
        pub const SET_TEXTURE: usize = 58;
    }
    pub mod system {
        pub const DEVICE_TO_ABSOLUTE_TRACKING_POSE: usize = 11;
        pub const POLL_NEXT_EVENT: usize = 29;
    }
    pub mod chaperone {
        pub const RESET_ZERO_POSE: usize = 8;
    }
}

#[repr(C)]
struct Vector2 {
    x: f32,
    y: f32,
}

#[repr(C)]
struct Texture {
    handle: *mut c_void,
    kind: i32,
    color_space: i32,
}

/// VREvent_t: what happened, then data of up to 48 bytes that nothing here reads.
#[repr(C)]
struct EventRecord {
    kind: u32,
    device: u32,
    age_seconds: f32,
    data: [u64; 6],
}

/// TrackedDevicePose_t.
#[repr(C)]
struct DevicePose {
    device_to_absolute: Matrix,
    velocity: [f32; 3],
    angular_velocity: [f32; 3],
    tracking_result: i32,
    valid: u8,
    connected: u8,
}

const _: () = assert!(size_of::<EventRecord>() == 64 && size_of::<DevicePose>() == 80 && size_of::<Texture>() == 16);

/// `IVRClientCore`, a C++ object: its first field is its table of methods.
#[repr(C)]
struct Core {
    methods: *const CoreMethods,
}

#[repr(C)]
struct CoreMethods {
    init: unsafe extern "C" fn(*mut Core, i32, *const c_char) -> i32,
    cleanup: unsafe extern "C" fn(*mut Core),
    is_interface_version_valid: *const c_void,
    generic_interface: unsafe extern "C" fn(*mut Core, *const c_char, *mut i32) -> *mut c_void,
    is_hmd_present: *const c_void,
    english_for_error: unsafe extern "C" fn(*mut Core, i32) -> *const c_char,
}

struct Library(HMODULE);

impl Library {
    fn load(path: &Path) -> io::Result<Library> {
        let wide: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
        // SAFETY: a NUL-terminated path. The altered search path has the library's own folder
        // searched for what it needs.
        let module = unsafe { LoadLibraryExW(wide.as_ptr(), null_mut(), LOAD_WITH_ALTERED_SEARCH_PATH) };
        if module.is_null() {
            return Err(io::Error::last_os_error());
        }
        Ok(Library(module))
    }
}

impl Drop for Library {
    fn drop(&mut self) {
        // SAFETY: loaded by this, and nothing of it is used past the fields declared before it.
        unsafe { FreeLibrary(self.0) };
    }
}

/// The client library, joined to a SteamVR that runs. Dropping it leaves SteamVR, then unloads.
struct Client {
    core: *mut Core,
    _library: Library,
}

impl Client {
    fn join(runtime: &Path) -> Result<Client, Refused> {
        let dll = runtime.join("bin").join("vrclient_x64.dll");
        let library = Library::load(&dll).map_err(|e| Refused::Other(format!("loading {}: {e}", dll.display())))?;
        // SAFETY: the export has this signature in every client library (openvr_api_public.cpp).
        let factory = unsafe { GetProcAddress(library.0, c"VRClientCoreFactory".as_ptr().cast()) }
            .map(|f| unsafe { std::mem::transmute::<_, unsafe extern "C" fn(*const c_char, *mut i32) -> *mut c_void>(f) })
            .ok_or_else(|| Refused::Other(format!("{} has no VRClientCoreFactory", dll.display())))?;
        let mut code = 0;
        // SAFETY: a NUL-terminated name and a place for the answer.
        let core = unsafe { factory(CORE_VERSION.as_ptr(), &mut code) }.cast::<Core>();
        if core.is_null() {
            return Err(Refused::Other(format!("{} does not offer {} (code {code})", dll.display(), CORE_VERSION.to_string_lossy())));
        }
        // SAFETY: the factory gave an IVRClientCore_003, whose methods these are.
        let error = unsafe { ((*(*core).methods).init)(core, BACKGROUND_APP, std::ptr::null()) };
        // A client that did not join is unloaded without a Cleanup, as OpenVR's own loader does.
        match error {
            0 => Ok(Client { core, _library: library }),
            INIT_NO_SERVER_FOR_BACKGROUND_APP | INIT_SHUTTING_DOWN => Err(Refused::NotRunning),
            error => Err(Refused::Other(said(core, error))),
        }
    }

    fn table(&self, version: &CStr) -> Result<Table, Refused> {
        let mut error = 0;
        // SAFETY: the core is joined, and the name is NUL-terminated.
        let table = unsafe { ((*(*self.core).methods).generic_interface)(self.core, version.as_ptr(), &mut error) };
        if table.is_null() || error != 0 {
            return Err(Refused::Other(format!("{}: {}", version.to_string_lossy(), said(self.core, error))));
        }
        Ok(Table(table.cast()))
    }
}

impl Drop for Client {
    fn drop(&mut self) {
        // SAFETY: joined, and what was got from it is used only by the Joined that owns this.
        unsafe { ((*(*self.core).methods).cleanup)(self.core) };
    }
}

/// SteamVR's own words for a refusal.
fn said(core: *mut Core, error: i32) -> String {
    // SAFETY: the library holds the text for as long as it is loaded.
    let text = unsafe { CStr::from_ptr(((*(*core).methods).english_for_error)(core, error)) };
    format!("{} ({error})", text.to_string_lossy())
}

/// One of SteamVR's interfaces as plain functions, in the order the header declares them.
#[derive(Clone, Copy)]
struct Table(*const *const c_void);

impl Table {
    /// SAFETY: `F` is the type of the function at `slot` in this interface's version.
    unsafe fn at<F: Copy>(self, slot: usize) -> F {
        const { assert!(size_of::<F>() == size_of::<*const c_void>()) };
        unsafe { self.0.add(slot).cast::<F>().read() }
    }
}

/// The SteamVR `registry` (`vrpath::file_in`) records.
pub struct Installed {
    pub registry: PathBuf,
}

impl SteamVr for Installed {
    type Link = Joined;

    fn join(&mut self) -> Result<Joined, Refused> {
        let runtime = vrpath::runtime(&self.registry).map_err(Refused::Other)?.ok_or(Refused::NotInstalled)?;
        let client = Client::join(&runtime)?;
        let (overlay, system, chaperone) = (client.table(OVERLAY_TABLE)?, client.table(SYSTEM_TABLE)?, client.table(CHAPERONE_TABLE)?);
        let mut joined = Joined { overlay, system, chaperone, screen: 0, _client: client };
        joined.make_screen().map_err(Refused::Other)?;
        Ok(joined)
    }
}

pub struct Joined {
    overlay: Table,
    system: Table,
    chaperone: Table,
    /// The overlay's handle, 0 until it is made.
    screen: u64,
    _client: Client,
}

impl Joined {
    fn make_screen(&mut self) -> Result<(), String> {
        // SAFETY: IVROverlay_027's CreateOverlay, given NUL-terminated names.
        let made = unsafe {
            let create: unsafe extern "C" fn(*const c_char, *const c_char, *mut u64) -> i32 = self.overlay.at(slot::overlay::CREATE);
            create(SCREEN_KEY.as_ptr(), SCREEN_NAME.as_ptr(), &mut self.screen)
        };
        self.ok("CreateOverlay", made)?;
        for flag in [FLAG_SIDE_BY_SIDE_PARALLEL, FLAG_IGNORE_TEXTURE_ALPHA] {
            // SAFETY: IVROverlay_027's SetOverlayFlag.
            let set = unsafe {
                let set: unsafe extern "C" fn(u64, u32, bool) -> i32 = self.overlay.at(slot::overlay::SET_FLAG);
                set(self.screen, flag, true)
            };
            self.ok("SetOverlayFlag", set)?;
        }
        self.set_number("SetOverlayWidthInMeters", slot::overlay::SET_WIDTH, WIDTH)?;
        self.place()
    }

    fn ok(&self, what: &str, error: i32) -> Result<(), String> {
        if error == 0 {
            return Ok(());
        }
        // SAFETY: IVROverlay_027's GetOverlayErrorNameFromEnum, whose text the library holds.
        let name = unsafe {
            let name: unsafe extern "C" fn(i32) -> *const c_char = self.overlay.at(slot::overlay::ERROR_NAME);
            CStr::from_ptr(name(error))
        };
        Err(format!("{what}: {} ({error})", name.to_string_lossy()))
    }

    fn set_number(&self, what: &str, slot: usize, value: f32) -> Result<(), String> {
        // SAFETY: the callers' slots all take the overlay and one number.
        let error = unsafe {
            let set: unsafe extern "C" fn(u64, f32) -> i32 = self.overlay.at(slot);
            set(self.screen, value)
        };
        self.ok(what, error)
    }

    fn on_screen(&self, what: &str, slot: usize) -> Result<(), String> {
        // SAFETY: the callers' slots all take the overlay alone.
        let error = unsafe {
            let act: unsafe extern "C" fn(u64) -> i32 = self.overlay.at(slot);
            act(self.screen)
        };
        self.ok(what, error)
    }

    /// Where a point of the screen is from the seated centre, (0, 0) its lower left and (1, 1)
    /// its upper right.
    fn point(&self, x: f32, y: f32) -> Result<[f32; 3], String> {
        let mut at: Matrix = [[0.0; 4]; 3];
        // SAFETY: IVROverlay_027's GetTransformForOverlayCoordinates, given a place for the answer.
        let error = unsafe {
            let find: unsafe extern "C" fn(u64, i32, Vector2, *mut Matrix) -> i32 = self.overlay.at(slot::overlay::TRANSFORM_FOR_COORDINATES);
            find(self.screen, SEATED, Vector2 { x, y }, &mut at)
        };
        self.ok("GetTransformForOverlayCoordinates", error)?;
        Ok(at.map(|row| row[3]))
    }
}

impl Link for Joined {
    fn event(&mut self) -> Option<Event> {
        loop {
            let mut event = EventRecord { kind: 0, device: 0, age_seconds: 0.0, data: [0; 6] };
            // SAFETY: IVRSystem_022's PollNextEvent, given a record and its size.
            let more = unsafe {
                let poll: unsafe extern "C" fn(*mut EventRecord, u32) -> bool = self.system.at(slot::system::POLL_NEXT_EVENT);
                poll(&mut event, size_of::<EventRecord>() as u32)
            };
            match (more, event.kind) {
                (false, _) => return None,
                (true, EVENT_QUIT) => return Some(Event::Quit),
                (true, EVENT_SEATED_ZERO_POSE_RESET) => return Some(Event::Recentred),
                (true, _) => {}
            }
        }
    }

    fn show(&mut self, picture: &Picture) -> Result<(), String> {
        let texture = Texture { handle: picture.handle as usize as *mut c_void, kind: TEXTURE_DXGI_SHARED_HANDLE, color_space: COLOR_SPACE_GAMMA };
        // SAFETY: IVROverlay_027's SetOverlayTexture, which reads the record before it returns.
        let error = unsafe {
            let set: unsafe extern "C" fn(u64, *const Texture) -> i32 = self.overlay.at(slot::overlay::SET_TEXTURE);
            set(self.screen, &texture)
        };
        self.ok("SetOverlayTexture", error)?;
        self.on_screen("ShowOverlay", slot::overlay::SHOW)
    }

    fn hide(&mut self) -> Result<(), String> {
        self.on_screen("HideOverlay", slot::overlay::HIDE)
    }

    fn place(&mut self) -> Result<(), String> {
        let at: Matrix = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, -DISTANCE]];
        // SAFETY: IVROverlay_027's SetOverlayTransformAbsolute, which reads the matrix before it returns.
        let error = unsafe {
            let set: unsafe extern "C" fn(u64, i32, *const Matrix) -> i32 = self.overlay.at(slot::overlay::SET_TRANSFORM_ABSOLUTE);
            set(self.screen, SEATED, &at)
        };
        self.ok("SetOverlayTransformAbsolute", error)
    }

    fn height(&mut self) -> Result<f32, String> {
        let (bottom, top) = (self.point(0.5, 0.0)?, self.point(0.5, 1.0)?);
        Ok((0..3).map(|i| (top[i] - bottom[i]).powi(2)).sum::<f32>().sqrt())
    }

    fn set_dot_aspect(&mut self, aspect: f32) -> Result<(), String> {
        self.set_number("SetOverlayTexelAspect", slot::overlay::SET_TEXEL_ASPECT, aspect)
    }

    fn head(&mut self) -> Option<Matrix> {
        let mut head = DevicePose { device_to_absolute: [[0.0; 4]; 3], velocity: [0.0; 3], angular_velocity: [0.0; 3], tracking_result: 0, valid: 0, connected: 0 };
        // SAFETY: IVRSystem_022's GetDeviceToAbsoluteTrackingPose, given room for one pose: the
        // headset is always device 0.
        unsafe {
            let read: unsafe extern "C" fn(i32, f32, *mut DevicePose, u32) = self.system.at(slot::system::DEVICE_TO_ABSOLUTE_TRACKING_POSE);
            read(SEATED, 0.0, &mut head, 1);
        }
        (head.valid != 0).then_some(head.device_to_absolute)
    }

    fn recenter(&mut self) {
        // SAFETY: IVRChaperone_004's ResetZeroPose.
        unsafe {
            let reset: unsafe extern "C" fn(i32) = self.chaperone.at(slot::chaperone::RESET_ZERO_POSE);
            reset(SEATED);
        }
    }
}

impl Drop for Joined {
    fn drop(&mut self) {
        if self.screen != 0 {
            // SAFETY: IVROverlay_027's DestroyOverlay. SteamVR takes the screen away as the client
            // leaves too, so a refusal here leaves nothing behind.
            unsafe {
                let destroy: unsafe extern "C" fn(u64) -> i32 = self.overlay.at(slot::overlay::DESTROY);
                destroy(self.screen);
            }
        }
    }
}
