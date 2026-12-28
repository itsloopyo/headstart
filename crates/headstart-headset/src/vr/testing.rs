// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! An OpenXR runtime for the tests, with a headset whose every move they script. It draws nothing:
//! it keeps what each frame was handed in with. Its graphics card is Windows' own software one.

use std::cell::RefCell;
use std::collections::{BTreeMap, VecDeque};
use std::ffi::{c_char, c_void, CStr};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

use openxr::sys::platform::LUID as XrLuid;
use openxr::sys::{self, pfn, Handle};
use openxr::{CompositionLayerFlags, Entry, EnvironmentBlendMode, EyeVisibility, Fovf, Posef, Quaternionf, SessionState, Time, Vector3f, Version};
use windows::core::Interface;
use windows::Win32::Graphics::Direct3D::D3D_FEATURE_LEVEL_11_0;
use windows::Win32::Graphics::Direct3D11::{
    ID3D11Device, ID3D11Texture2D, D3D11_BIND_RENDER_TARGET, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_READ, D3D11_MAPPED_SUBRESOURCE, D3D11_MAP_READ, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT,
    D3D11_USAGE_STAGING,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIAdapter1, IDXGIDevice, IDXGIFactory4};

use super::pose;

pub const NAME: &str = "HeadStart's test runtime";
pub const HEADSET: &str = "HeadStart's test headset";
/// What each eye sees, and the two are not alike.
pub const FOV: [Fovf; 2] = [Fovf { angle_left: -0.95, angle_right: 0.7, angle_up: 0.8, angle_down: -0.85 }, Fovf { angle_left: -0.7, angle_right: 0.95, angle_up: 0.8, angle_down: -0.85 }];
/// Longer than anything takes that a test waits for.
const PATIENCE: Duration = Duration::from_secs(20);
const SRGB: i64 = 29;
const IMAGES: u32 = 3;
const SYSTEM: u64 = 7;

/// The eyes from the head: 64 mm apart, and turned a little outwards, as some headsets' are.
pub fn eyes() -> [Posef; 2] {
    [(-0.032, 0.05f32), (0.032, -0.05)].map(|(x, left)| {
        let (sin, cos) = (left / 2.0).sin_cos();
        Posef { orientation: Quaternionf { x: 0.0, y: sin, z: 0.0, w: cos }, position: Vector3f { x, y: 0.0, z: -0.01 } }
    })
}

/// Pixels of a layer, as they were in the swapchain when the frame was handed in.
#[derive(Debug, Clone, PartialEq)]
pub struct Pixels {
    pub width: u32,
    pub height: u32,
    pub rgba: Vec<[u8; 4]>,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Layer {
    World { eyes: [(Posef, Fovf, Pixels); 2], flags: CompositionLayerFlags },
    Panel { seen_by: EyeVisibility, pose: Posef, metres: (f32, f32), pixels: Pixels, flags: CompositionLayerFlags },
}

/// A frame as it was handed in.
#[derive(Debug, Clone)]
pub struct Frame {
    pub time: Time,
    pub layers: Vec<Layer>,
}

#[derive(Debug, Clone, Copy)]
pub enum Said {
    State(SessionState),
    /// Where the player stands counts from elsewhere from `at` on: where that is from the place
    /// before, if the runtime knows.
    Moved { at: Time, to: Option<Posef> },
    InstanceLost,
    EventsLost(u32),
}

/// How well the runtime knows where the headset is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tracking {
    Full,
    /// How it is turned, and only a guess at its place.
    Turns,
    /// Both are guesses, or where it was last: Virtual Desktop's runtime says even that of a
    /// headset it has never seen.
    Guessed,
    Lost,
}

impl Tracking {
    fn flags(self) -> sys::SpaceLocationFlags {
        use sys::SpaceLocationFlags as F;
        let guessed = F::ORIENTATION_VALID | F::POSITION_VALID;
        match self {
            Tracking::Full => guessed | F::ORIENTATION_TRACKED | F::POSITION_TRACKED,
            Tracking::Turns => guessed | F::ORIENTATION_TRACKED,
            Tracking::Guessed => guessed,
            Tracking::Lost => F::EMPTY,
        }
    }
}

/// In nanoseconds.
const AHEAD: i64 = 21_500_000;

/// What the tests set. It may change at any time.
pub struct Script {
    /// A runtime is set up on this PC.
    pub installed: bool,
    pub direct3d_11: bool,
    /// The headset is there.
    pub headset: bool,
    pub layers: Vec<&'static str>,
    /// The runtime goes through a session's states by itself, from its making on and once it is
    /// asked to end. Otherwise only what a test says is said.
    pub by_itself: bool,
    pub tracking: Tracking,
    /// The headset is one that can know its place, and not only how it is turned.
    pub knows_its_place: bool,
    pub head: Posef,
    /// What it asks for, for one eye.
    pub size: (u32, u32),
    /// From one frame to the next, in nanoseconds.
    pub period: i64,
    /// The headset's rate, where the runtime has the extension that says it.
    pub rate: Option<f32>,
    pub should_render: bool,
    /// A frame handed in this long after it was let go of is missed, and the time of the next is one more frame on.
    pub late_after: Option<Duration>,
    /// Nothing comes back from waiting for a frame.
    pub hangs: bool,
    /// HeadStart is kept waiting for a swapchain's image, with nothing copied into it yet.
    pub stops: bool,
    /// The pixels of each layer are kept, which waits for the graphics card.
    pub looks: bool,
    /// What the next call of a function answers in place of doing anything.
    pub fails: BTreeMap<&'static str, sys::Result>,

    kept: Kept,
}

/// What the runtime keeps for itself.
#[derive(Default)]
struct Kept {
    adapter: (u32, i32),
    /// HeadStart has asked this instance which graphics card it wants.
    named_adapter: bool,
    now: i64,
    /// How many frames may still begin, None for as many as come.
    left: Option<u32>,
    /// HeadStart waits for a frame that is not let go yet.
    waiting: bool,
    /// HeadStart is kept waiting by `stops`.
    stopped: bool,
    says: VecDeque<Said>,
    /// Everything said was heard, and what came of it is over: HeadStart asked and there was nothing.
    asked_in_vain: bool,
    /// The state HeadStart was last told of.
    state: Option<SessionState>,
    running: bool,
    leaving: bool,
    /// By [`Runtime::leaves_us`].
    left_us: bool,
    /// It asked for pictures in the frame at hand.
    wants: bool,
    waited: Option<i64>,
    begun: Option<i64>,
    /// When the frame at hand was let go of, and whether the last was handed in too late.
    let_go: Option<Instant>,
    missed: bool,
    device: Option<ID3D11Device>,
    handles: u64,
    alive: BTreeMap<u64, &'static str>,
    local: u64,
    viewer: u64,
    chains: BTreeMap<u64, Chain>,
    frames: Vec<Frame>,
    /// How many there were when one was last let go.
    before: usize,
    calls: Vec<&'static str>,
    /// What HeadStart did that OpenXR does not allow.
    wrong: Vec<String>,
}

struct Chain {
    size: (u32, u32),
    images: Vec<ID3D11Texture2D>,
    next: u32,
    acquired: Option<u32>,
    waited: bool,
    released: Option<u32>,
}

pub(super) struct Inner {
    script: Mutex<Script>,
    moved: Condvar,
}

/// The tests' hold on the runtime. Once dropped it lets every frame through, so that HeadStart's
/// thread can end.
pub struct Runtime(pub(super) Arc<Inner>);

thread_local! {
    /// OpenXR's functions are not told whose they are, and all are called on HeadStart's one thread.
    static HERE: RefCell<Option<Arc<Inner>>> = const { RefCell::new(None) };
}

impl Default for Runtime {
    fn default() -> Runtime {
        let adapter = unsafe {
            let factory: IDXGIFactory4 = CreateDXGIFactory1().unwrap();
            factory.EnumWarpAdapter::<IDXGIAdapter1>().unwrap().GetDesc1().unwrap().AdapterLuid
        };
        let script = Script {
            installed: true,
            direct3d_11: true,
            headset: true,
            layers: Vec::new(),
            by_itself: true,
            tracking: Tracking::Full,
            knows_its_place: true,
            head: Posef::IDENTITY,
            size: (16, 12),
            period: 10_000_000,
            rate: None,
            should_render: true,
            late_after: None,
            hangs: false,
            stops: false,
            looks: true,
            fails: BTreeMap::new(),
            kept: Kept { adapter: (adapter.LowPart, adapter.HighPart), now: 1_000_000_000, left: Some(0), ..Kept::default() },
        };
        Runtime(Arc::new(Inner { script: Mutex::new(script), moved: Condvar::new() }))
    }
}

impl Drop for Runtime {
    fn drop(&mut self) {
        self.run_free();
        self.script(|s| (s.hangs, s.stops) = (false, false));
    }
}

impl Runtime {
    /// For [`super::Vr::start`].
    pub fn entry(&self) -> impl FnMut() -> openxr::Result<Entry> + Send + 'static {
        let inner = self.0.clone();
        move || {
            HERE.set(Some(inner.clone()));
            // SAFETY: a pointer for every function of OpenXR 1.0.
            unsafe { Entry::from_get_instance_proc_addr(get_instance_proc_addr, &()) }
        }
    }

    pub fn script<R>(&self, change: impl FnOnce(&mut Script) -> R) -> R {
        let changed = change(&mut self.0.script.lock().unwrap());
        self.0.moved.notify_all();
        changed
    }

    pub fn head(&self, head: Posef) {
        self.script(|s| s.head = head);
    }

    pub fn say(&self, said: Said) {
        self.script(|s| {
            s.kept.says.push_back(said);
            s.kept.asked_in_vain = false;
        });
    }

    /// The time of the frame after the last.
    pub fn next_time(&self) -> Time {
        self.script(|s| Time::from_nanos(s.kept.now + s.period))
    }

    /// Lets the headset's clock run on with no frame.
    pub fn pass(&self, nanos: i64) {
        self.script(|s| s.kept.now += nanos);
    }

    /// What Virtual Desktop's runtime does once its link has dropped or the player has quit there:
    /// it wants no picture any more of the session at hand or, if there is none, of the next, and
    /// says nothing about it. The session after that is as any other.
    pub fn leaves_us(&self) {
        self.script(|s| s.kept.left_us = true);
    }

    fn wait_until(&self, what: &str, done: impl Fn(&Script) -> bool) {
        let (script, waited) = self.0.moved.wait_timeout_while(self.0.script.lock().unwrap(), PATIENCE, |s| !done(s)).unwrap();
        let (calls, wrong) = (script.kept.calls.clone(), script.kept.wrong.clone());
        drop(script);
        assert!(!waited.timed_out(), "waited in vain until {what}; the calls were {calls:?}, and wrong was {wrong:?}");
    }

    /// Lets one frame go, and answers it once HeadStart is done with it.
    pub fn frame(&self) -> Frame {
        self.go();
        self.handed_in()
    }

    /// Lets one frame go.
    pub fn go(&self) {
        self.script(|s| {
            s.kept.left = Some(1);
            s.kept.before = s.kept.frames.len();
        });
    }

    /// The frame that was last let go, once HeadStart is done with it.
    pub fn handed_in(&self) -> Frame {
        let before = self.script(|s| s.kept.before);
        self.wait_until("a frame is handed in", |s| s.kept.frames.len() > before && (s.kept.waiting || !s.kept.running));
        self.script(|s| s.kept.frames[before].clone())
    }

    /// The last frame that was handed in, if there has been one.
    pub fn last(&self) -> Option<Frame> {
        self.script(|s| s.kept.frames.last().cloned())
    }

    /// The headset is on the PC's first graphics card, where a game draws, and not on Windows' software renderer.
    pub fn on_first_card(&self) {
        let card = unsafe {
            let factory: IDXGIFactory4 = CreateDXGIFactory1().unwrap();
            factory.EnumAdapters1(0).unwrap().GetDesc1().unwrap().AdapterLuid
        };
        self.script(|s| s.kept.adapter = (card.LowPart, card.HighPart));
    }

    /// Lets frames go as they come, from here on.
    pub fn run_free(&self) {
        self.script(|s| s.kept.left = None);
    }

    /// Waits until HeadStart is kept waiting, by [`Script::stops`].
    pub fn stopped(&self) {
        self.wait_until("HeadStart waits for a swapchain's image", |s| s.kept.stopped);
    }

    /// The device HeadStart made, which only one thread may use at a time.
    pub fn device(&self) -> ID3D11Device {
        self.script(|s| s.kept.device.clone()).expect("there is a session")
    }

    /// Waits until HeadStart has heard all that the runtime has said.
    pub fn heard(&self) {
        self.wait_until("HeadStart has heard everything", |s| s.kept.says.is_empty() && s.kept.asked_in_vain);
    }

    pub fn called(&self, call: &str, times: usize) {
        self.wait_until(&format!("{call} was called {times} times"), |s| s.kept.calls.iter().filter(|c| **c == call).count() >= times);
    }

    /// What was made, begun, ended and let go of, in order.
    pub fn calls(&self) -> Vec<&'static str> {
        self.script(|s| s.kept.calls.clone())
    }

    /// Nothing that OpenXR does not allow was done.
    pub fn assert_right(&self) {
        let wrong = self.script(|s| s.kept.wrong.clone());
        assert!(wrong.is_empty(), "{wrong:#?}");
    }

    /// As [`Runtime::assert_right`], and nothing is left that was made.
    pub fn assert_left(&self) {
        self.assert_right();
        let alive = self.script(|s| s.kept.alive.clone());
        assert!(alive.is_empty(), "{alive:?}");
    }
}

impl Kept {
    fn made(&mut self, what: &'static str) -> u64 {
        self.handles += 1;
        self.alive.insert(self.handles, what);
        self.handles
    }

    fn gone(&mut self, handle: u64, what: &'static str) -> sys::Result {
        if self.alive.remove(&handle) != Some(what) {
            self.wrong.push(format!("let go of {what} {handle}, which is none"));
            return sys::Result::ERROR_HANDLE_INVALID;
        }
        sys::Result::SUCCESS
    }

    fn refuse(&mut self, why: String, with: sys::Result) -> sys::Result {
        self.wrong.push(why);
        with
    }

    /// The head and the eyes are looked for at the time of the frame at hand, from where the
    /// player stands.
    fn looked_for(&mut self, base: sys::Space, at: Time) {
        if base.into_raw() != self.local {
            self.wrong.push("something is looked for from elsewhere than where the player stands".into());
        }
        if self.begun != Some(at.as_nanos()) {
            self.wrong.push(format!("something is looked for at {}, and the frame at hand is {:?}", at.as_nanos(), self.begun));
        }
    }

    fn part(&mut self, part: &sys::SwapchainSubImage, looks: bool) -> Pixels {
        let rect = part.image_rect;
        let (width, height) = (rect.extent.width as u32, rect.extent.height as u32);
        let none = Pixels { width, height, rgba: Vec::new() };
        let Some(chain) = self.chains.get(&part.swapchain.into_raw()) else {
            self.wrong.push("a layer names a swapchain that is none".into());
            return none;
        };
        let Some(image) = chain.released else {
            self.wrong.push("a layer names a swapchain no image of which was ever filled".into());
            return none;
        };
        let (left, top) = (rect.offset.x as u32, rect.offset.y as u32);
        if left + width > chain.size.0 || top + height > chain.size.1 || width == 0 || height == 0 || part.image_array_index != 0 {
            self.wrong.push(format!("a layer names {rect:?} of a swapchain of {:?}", chain.size));
            return none;
        }
        if !looks {
            return none;
        }
        let whole = pixels(self.device.as_ref().expect("a swapchain has a session"), &chain.images[image as usize]);
        let rgba = (top..top + height).flat_map(|y| (left..left + width).map(move |x| (y * chain.size.0 + x) as usize)).map(|i| whole.rgba[i]).collect();
        Pixels { width, height, rgba }
    }

    fn layer(&mut self, layer: *const sys::CompositionLayerBaseHeader, looks: bool) -> Option<Layer> {
        // SAFETY: HeadStart's own, for as long as the call. The type says which it is.
        let header = unsafe { &*layer };
        if header.space.into_raw() != self.local {
            self.wrong.push("a layer is not placed from where the player stands".into());
        }
        match header.ty {
            sys::CompositionLayerProjection::TYPE => {
                // SAFETY: as above.
                let world = unsafe { &*layer.cast::<sys::CompositionLayerProjection>() };
                if world.view_count != 2 {
                    self.wrong.push(format!("a world for {} eyes", world.view_count));
                    return None;
                }
                let eyes = [0, 1].map(|i| {
                    // SAFETY: as above, and there are two.
                    let view = unsafe { &*world.views.add(i) };
                    (view.pose, view.fov, self.part(&view.sub_image, looks))
                });
                Some(Layer::World { eyes, flags: world.layer_flags })
            }
            sys::CompositionLayerQuad::TYPE => {
                // SAFETY: as above.
                let quad = unsafe { &*layer.cast::<sys::CompositionLayerQuad>() };
                Some(Layer::Panel { seen_by: quad.eye_visibility, pose: quad.pose, metres: (quad.size.width, quad.size.height), pixels: self.part(&quad.sub_image, looks), flags: quad.layer_flags })
            }
            other => {
                self.wrong.push(format!("a layer of type {other:?}"));
                None
            }
        }
    }
}

/// What is in `texture`, whose pixels are four bytes each.
pub fn pixels(device: &ID3D11Device, texture: &ID3D11Texture2D) -> Pixels {
    let (mut desc, mut copy, mut at) = (D3D11_TEXTURE2D_DESC::default(), None, D3D11_MAPPED_SUBRESOURCE::default());
    // SAFETY: a texture of this device, and a copy of its shape that is read while it is mapped.
    unsafe {
        texture.GetDesc(&mut desc);
        let staging = D3D11_TEXTURE2D_DESC { Usage: D3D11_USAGE_STAGING, BindFlags: 0, MiscFlags: 0, CPUAccessFlags: D3D11_CPU_ACCESS_READ.0 as u32, ..desc };
        device.CreateTexture2D(&staging, None, Some(&mut copy)).unwrap();
        let (copy, context) = (copy.unwrap(), device.GetImmediateContext().unwrap());
        context.CopyResource(&copy, texture);
        context.Map(&copy, 0, D3D11_MAP_READ, 0, Some(&mut at)).unwrap();
        let row = |y: u32| std::slice::from_raw_parts(at.pData.cast::<u8>().add((y * at.RowPitch) as usize).cast::<[u8; 4]>(), desc.Width as usize).to_vec();
        let rgba = (0..desc.Height).flat_map(row).collect();
        context.Unmap(&copy, 0);
        Pixels { width: desc.Width, height: desc.Height, rgba }
    }
}

/// The script of the thread at hand, or what the call fails with.
macro_rules! script {
    ($name:literal, $inner:ident, $script:ident) => {
        let $inner = HERE.with_borrow(|h| h.clone()).expect("only HeadStart's thread calls OpenXR");
        #[allow(unused_mut)]
        let mut $script = $inner.script.lock().unwrap();
        if let Some(e) = $script.fails.remove($name) {
            return e;
        }
    };
}

/// Answers an array as OpenXR does: how long it is, and then itself.
///
/// # Safety
/// `count` can be written, and `out` too, for `room` items.
unsafe fn answer<T: Clone>(items: &[T], room: u32, count: *mut u32, out: *mut T) -> sys::Result {
    // SAFETY: the caller's word.
    unsafe {
        count.write(items.len() as u32);
        if room == 0 {
            return sys::Result::SUCCESS;
        }
        if (room as usize) < items.len() {
            return sys::Result::ERROR_SIZE_INSUFFICIENT;
        }
        for (i, item) in items.iter().enumerate() {
            out.add(i).write(item.clone());
        }
    }
    sys::Result::SUCCESS
}

fn text<const N: usize>(text: &str) -> [c_char; N] {
    assert!(text.len() < N);
    let mut into = [0; N];
    for (into, byte) in into.iter_mut().zip(text.bytes()) {
        *into = byte as c_char;
    }
    into
}

unsafe extern "system" fn enumerate_api_layer_properties(room: u32, count: *mut u32, out: *mut sys::ApiLayerProperties) -> sys::Result {
    script!("xrEnumerateApiLayerProperties", inner, s);
    let layer = |name: &&str| sys::ApiLayerProperties {
        ty: sys::ApiLayerProperties::TYPE,
        next: std::ptr::null_mut(),
        layer_name: text(name),
        spec_version: Version::new(1, 0, 0),
        layer_version: 1,
        description: text(""),
    };
    unsafe { answer(&s.layers.iter().map(layer).collect::<Vec<_>>(), room, count, out) }
}

unsafe extern "system" fn enumerate_instance_extension_properties(_: *const c_char, room: u32, count: *mut u32, out: *mut sys::ExtensionProperties) -> sys::Result {
    script!("xrEnumerateInstanceExtensionProperties", inner, s);
    if !s.installed {
        return sys::Result::ERROR_RUNTIME_UNAVAILABLE;
    }
    let offered = if s.direct3d_11 { "XR_KHR_D3D11_enable" } else { "XR_KHR_vulkan_enable2" };
    let rate = s.rate.map(|_| "XR_FB_display_refresh_rate");
    let property = |name| sys::ExtensionProperties { ty: sys::ExtensionProperties::TYPE, next: std::ptr::null_mut(), extension_name: text(name), extension_version: 1 };
    let extensions: Vec<_> = [offered, "XR_KHR_win32_convert_performance_counter_time"].into_iter().chain(rate).map(property).collect();
    unsafe { answer(&extensions, room, count, out) }
}

unsafe extern "system" fn create_instance(_: *const sys::InstanceCreateInfo, out: *mut sys::Instance) -> sys::Result {
    script!("xrCreateInstance", inner, s);
    s.kept.calls.push("xrCreateInstance");
    if s.kept.alive.values().any(|k| *k == "instance") {
        return s.kept.refuse("a second instance beside the first".into(), sys::Result::ERROR_LIMIT_REACHED);
    }
    unsafe { out.write(sys::Instance::from_raw(s.kept.made("instance"))) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn destroy_instance(instance: sys::Instance) -> sys::Result {
    script!("xrDestroyInstance", inner, s);
    s.kept.calls.push("xrDestroyInstance");
    s.kept.says.clear();
    s.kept.named_adapter = false;
    let gone = s.kept.gone(instance.into_raw(), "instance");
    inner.moved.notify_all();
    gone
}

unsafe extern "system" fn get_instance_properties(_: sys::Instance, out: *mut sys::InstanceProperties) -> sys::Result {
    script!("xrGetInstanceProperties", inner, _s);
    unsafe { out.write(sys::InstanceProperties { ty: sys::InstanceProperties::TYPE, next: std::ptr::null_mut(), runtime_version: Version::new(1, 2, 3), runtime_name: text(NAME) }) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn get_system(_: sys::Instance, _: *const sys::SystemGetInfo, out: *mut sys::SystemId) -> sys::Result {
    script!("xrGetSystem", inner, s);
    if !s.headset {
        return sys::Result::ERROR_FORM_FACTOR_UNAVAILABLE;
    }
    unsafe { out.write(sys::SystemId::from_raw(SYSTEM)) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn get_system_properties(_: sys::Instance, system_id: sys::SystemId, out: *mut sys::SystemProperties) -> sys::Result {
    script!("xrGetSystemProperties", inner, s);
    unsafe {
        out.write(sys::SystemProperties {
            ty: sys::SystemProperties::TYPE,
            next: std::ptr::null_mut(),
            system_id,
            vendor_id: 1,
            system_name: text(HEADSET),
            graphics_properties: sys::SystemGraphicsProperties { max_swapchain_image_height: 16384, max_swapchain_image_width: 16384, max_layer_count: 16 },
            tracking_properties: sys::SystemTrackingProperties { orientation_tracking: sys::TRUE, position_tracking: s.knows_its_place.into() },
        })
    };
    sys::Result::SUCCESS
}

unsafe extern "system" fn get_graphics_requirements(_: sys::Instance, _: sys::SystemId, out: *mut sys::GraphicsRequirementsD3D11KHR) -> sys::Result {
    script!("xrGetD3D11GraphicsRequirementsKHR", inner, s);
    let (low, high) = s.kept.adapter;
    s.kept.named_adapter = true;
    unsafe {
        out.write(sys::GraphicsRequirementsD3D11KHR {
            ty: sys::GraphicsRequirementsD3D11KHR::TYPE,
            next: std::ptr::null_mut(),
            adapter_luid: XrLuid { LowPart: low, HighPart: high },
            min_feature_level: D3D_FEATURE_LEVEL_11_0.0,
        })
    };
    sys::Result::SUCCESS
}

unsafe extern "system" fn enumerate_views(_: sys::Instance, _: sys::SystemId, _: sys::ViewConfigurationType, room: u32, count: *mut u32, out: *mut sys::ViewConfigurationView) -> sys::Result {
    script!("xrEnumerateViewConfigurationViews", inner, s);
    let view = sys::ViewConfigurationView {
        ty: sys::ViewConfigurationView::TYPE,
        next: std::ptr::null_mut(),
        recommended_image_rect_width: s.size.0,
        max_image_rect_width: 8192,
        recommended_image_rect_height: s.size.1,
        max_image_rect_height: 8192,
        recommended_swapchain_sample_count: 1,
        max_swapchain_sample_count: 4,
    };
    unsafe { answer(&[view, view], room, count, out) }
}

unsafe extern "system" fn enumerate_blend_modes(_: sys::Instance, _: sys::SystemId, _: sys::ViewConfigurationType, room: u32, count: *mut u32, out: *mut EnvironmentBlendMode) -> sys::Result {
    script!("xrEnumerateEnvironmentBlendModes", inner, _s);
    unsafe { answer(&[EnvironmentBlendMode::ALPHA_BLEND, EnvironmentBlendMode::OPAQUE], room, count, out) }
}

unsafe extern "system" fn create_session(_: sys::Instance, info: *const sys::SessionCreateInfo, out: *mut sys::Session) -> sys::Result {
    script!("xrCreateSession", inner, s);
    s.kept.calls.push("xrCreateSession");
    if unsafe { (*info).system_id }.into_raw() != SYSTEM {
        return s.kept.refuse("a session for a system that is none".into(), sys::Result::ERROR_SYSTEM_INVALID);
    }
    if !s.kept.named_adapter {
        return s.kept.refuse("a session is made before it was asked for which graphics card".into(), sys::Result::ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING);
    }
    // SAFETY: the one binding there is.
    let device = unsafe { (*(*info).next.cast::<sys::GraphicsBindingD3D11KHR>()).device };
    let device = unsafe { ID3D11Device::from_raw_borrowed(&device) }.expect("a session is made with a device").clone();
    let on = unsafe { device.cast::<IDXGIDevice>().unwrap().GetAdapter().unwrap().GetDesc() }.unwrap().AdapterLuid;
    if (on.LowPart, on.HighPart) != s.kept.adapter {
        return s.kept.refuse("a session with a device on another graphics card".into(), sys::Result::ERROR_GRAPHICS_DEVICE_INVALID);
    }
    s.kept.device = Some(device);
    if s.by_itself {
        s.kept.says.extend([SessionState::IDLE, SessionState::READY].map(Said::State));
    }
    s.kept.leaving = false;
    unsafe { out.write(sys::Session::from_raw(s.kept.made("session"))) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn destroy_session(session: sys::Session) -> sys::Result {
    script!("xrDestroySession", inner, s);
    s.kept.calls.push("xrDestroySession");
    (s.kept.running, s.kept.waited, s.kept.begun, s.kept.state) = (false, None, None, None);
    (s.kept.device, s.kept.left_us) = (None, false);
    let gone = s.kept.gone(session.into_raw(), "session");
    inner.moved.notify_all();
    gone
}

unsafe extern "system" fn begin_session(_: sys::Session, info: *const sys::SessionBeginInfo) -> sys::Result {
    script!("xrBeginSession", inner, s);
    s.kept.calls.push("xrBeginSession");
    if unsafe { (*info).primary_view_configuration_type } != sys::ViewConfigurationType::PRIMARY_STEREO {
        return s.kept.refuse("a session is begun for something else than two eyes".into(), sys::Result::ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED);
    }
    if s.kept.running {
        return s.kept.refuse("a session that runs is begun".into(), sys::Result::ERROR_SESSION_RUNNING);
    }
    if s.kept.state != Some(SessionState::READY) {
        return s.kept.refuse("a session that is not ready is begun".into(), sys::Result::ERROR_SESSION_NOT_READY);
    }
    s.kept.running = true;
    if s.by_itself {
        s.kept.says.extend([SessionState::SYNCHRONIZED, SessionState::VISIBLE, SessionState::FOCUSED].map(Said::State));
    }
    inner.moved.notify_all();
    sys::Result::SUCCESS
}

unsafe extern "system" fn end_session(_: sys::Session) -> sys::Result {
    script!("xrEndSession", inner, s);
    s.kept.calls.push("xrEndSession");
    if !s.kept.running {
        return s.kept.refuse("a session that does not run is ended".into(), sys::Result::ERROR_SESSION_NOT_RUNNING);
    }
    if s.kept.state != Some(SessionState::STOPPING) {
        return s.kept.refuse("a session that is not stopping is ended".into(), sys::Result::ERROR_SESSION_NOT_STOPPING);
    }
    (s.kept.running, s.kept.waited, s.kept.begun) = (false, None, None);
    if s.by_itself {
        s.kept.says.push_back(Said::State(SessionState::IDLE));
        if s.kept.leaving {
            s.kept.says.push_back(Said::State(SessionState::EXITING));
        }
    }
    inner.moved.notify_all();
    sys::Result::SUCCESS
}

unsafe extern "system" fn request_exit_session(_: sys::Session) -> sys::Result {
    script!("xrRequestExitSession", inner, s);
    s.kept.calls.push("xrRequestExitSession");
    if !s.kept.running {
        return s.kept.refuse("a session that does not run is asked to end".into(), sys::Result::ERROR_SESSION_NOT_RUNNING);
    }
    s.kept.leaving = true;
    if s.by_itself {
        s.kept.says.push_back(Said::State(SessionState::STOPPING));
    }
    sys::Result::SUCCESS
}

unsafe extern "system" fn create_reference_space(_: sys::Session, info: *const sys::ReferenceSpaceCreateInfo, out: *mut sys::Space) -> sys::Result {
    script!("xrCreateReferenceSpace", inner, s);
    let space = s.kept.made("space");
    match unsafe { (*info).reference_space_type } {
        sys::ReferenceSpaceType::LOCAL => s.kept.local = space,
        sys::ReferenceSpaceType::VIEW => s.kept.viewer = space,
        other => return s.kept.refuse(format!("a space of type {other:?}"), sys::Result::ERROR_REFERENCE_SPACE_UNSUPPORTED),
    }
    unsafe { out.write(sys::Space::from_raw(space)) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn destroy_space(space: sys::Space) -> sys::Result {
    script!("xrDestroySpace", inner, s);
    s.kept.gone(space.into_raw(), "space")
}

unsafe extern "system" fn enumerate_swapchain_formats(_: sys::Session, room: u32, count: *mut u32, out: *mut i64) -> sys::Result {
    script!("xrEnumerateSwapchainFormats", inner, _s);
    unsafe { answer(&[91, SRGB], room, count, out) }
}

unsafe extern "system" fn create_swapchain(_: sys::Session, info: *const sys::SwapchainCreateInfo, out: *mut sys::Swapchain) -> sys::Result {
    script!("xrCreateSwapchain", inner, s);
    s.kept.calls.push("xrCreateSwapchain");
    let info = unsafe { &*info };
    if (info.format, info.sample_count, info.face_count, info.array_size, info.mip_count) != (SRGB, 1, 1, 1, 1) {
        return s.kept.refuse(format!("a swapchain of format {} with {} samples", info.format, info.sample_count), sys::Result::ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED);
    }
    let desc = D3D11_TEXTURE2D_DESC {
        Width: info.width,
        Height: info.height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R8G8B8A8_TYPELESS,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
        CPUAccessFlags: 0,
        MiscFlags: 0,
    };
    let device = s.kept.device.clone().expect("a session has a device");
    let image = |_| {
        let mut texture = None;
        // SAFETY: a place for the answer.
        unsafe { device.CreateTexture2D(&desc, None, Some(&mut texture)) }.unwrap();
        texture.unwrap()
    };
    let images = (0..IMAGES).map(image).collect();
    let handle = s.kept.made("swapchain");
    s.kept.chains.insert(handle, Chain { size: (info.width, info.height), images, next: 0, acquired: None, waited: false, released: None });
    unsafe { out.write(sys::Swapchain::from_raw(handle)) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn destroy_swapchain(swapchain: sys::Swapchain) -> sys::Result {
    script!("xrDestroySwapchain", inner, s);
    s.kept.chains.remove(&swapchain.into_raw());
    s.kept.gone(swapchain.into_raw(), "swapchain")
}

unsafe extern "system" fn enumerate_swapchain_images(swapchain: sys::Swapchain, room: u32, count: *mut u32, out: *mut sys::SwapchainImageBaseHeader) -> sys::Result {
    script!("xrEnumerateSwapchainImages", inner, s);
    let Some(chain) = s.kept.chains.get(&swapchain.into_raw()) else { return sys::Result::ERROR_HANDLE_INVALID };
    let images: Vec<_> = chain.images.iter().map(|i| sys::SwapchainImageD3D11KHR { ty: sys::SwapchainImageD3D11KHR::TYPE, next: std::ptr::null_mut(), texture: i.as_raw() }).collect();
    unsafe { answer(&images, room, count, out.cast()) }
}

unsafe extern "system" fn acquire_swapchain_image(swapchain: sys::Swapchain, _: *const sys::SwapchainImageAcquireInfo, out: *mut u32) -> sys::Result {
    script!("xrAcquireSwapchainImage", inner, s);
    let Some(chain) = s.kept.chains.get_mut(&swapchain.into_raw()) else { return sys::Result::ERROR_HANDLE_INVALID };
    if chain.acquired.is_some() {
        return s.kept.refuse("an image is taken before the last was given back".into(), sys::Result::ERROR_CALL_ORDER_INVALID);
    }
    unsafe { out.write(chain.next) };
    (chain.acquired, chain.waited) = (Some(chain.next), false);
    chain.next = (chain.next + 1) % IMAGES;
    sys::Result::SUCCESS
}

unsafe extern "system" fn wait_swapchain_image(swapchain: sys::Swapchain, _: *const sys::SwapchainImageWaitInfo) -> sys::Result {
    script!("xrWaitSwapchainImage", inner, s);
    if s.stops {
        s.kept.stopped = true;
        inner.moved.notify_all();
        s = inner.moved.wait_while(s, |s| s.stops).unwrap();
        s.kept.stopped = false;
    }
    let Some(chain) = s.kept.chains.get_mut(&swapchain.into_raw()) else { return sys::Result::ERROR_HANDLE_INVALID };
    if chain.acquired.is_none() {
        return s.kept.refuse("an image is waited for and none was taken".into(), sys::Result::ERROR_CALL_ORDER_INVALID);
    }
    chain.waited = true;
    sys::Result::SUCCESS
}

unsafe extern "system" fn release_swapchain_image(swapchain: sys::Swapchain, _: *const sys::SwapchainImageReleaseInfo) -> sys::Result {
    script!("xrReleaseSwapchainImage", inner, s);
    let Some(chain) = s.kept.chains.get_mut(&swapchain.into_raw()) else { return sys::Result::ERROR_HANDLE_INVALID };
    if !chain.waited {
        return s.kept.refuse("an image is given back that was not waited for".into(), sys::Result::ERROR_CALL_ORDER_INVALID);
    }
    chain.waited = false;
    chain.released = chain.acquired.take();
    sys::Result::SUCCESS
}

unsafe extern "system" fn wait_frame(_: sys::Session, _: *const sys::FrameWaitInfo, out: *mut sys::FrameState) -> sys::Result {
    script!("xrWaitFrame", inner, s);
    if !s.kept.running {
        return s.kept.refuse("a frame is waited for with no session that runs".into(), sys::Result::ERROR_SESSION_NOT_RUNNING);
    }
    s.kept.waiting = true;
    inner.moved.notify_all();
    s = inner.moved.wait_while(s, |s| s.hangs || s.kept.left == Some(0)).unwrap();
    s.kept.waiting = false;
    match &mut s.kept.left {
        Some(left) => *left -= 1,
        // As a headset would, if a quick one.
        None => s = inner.moved.wait_timeout(s, Duration::from_millis(1)).unwrap().0,
    }
    s.kept.now += s.period * if std::mem::take(&mut s.kept.missed) { 2 } else { 1 };
    s.kept.let_go = Some(Instant::now());
    s.kept.wants = s.should_render && !s.kept.left_us;
    let now = s.kept.now;
    if s.kept.waited.replace(now).is_some() {
        s.kept.wrong.push("a frame is waited for before the last was begun".into());
    }
    unsafe {
        out.write(sys::FrameState {
            ty: sys::FrameState::TYPE,
            next: std::ptr::null_mut(),
            predicted_display_time: Time::from_nanos(s.kept.now),
            predicted_display_period: openxr::Duration::from_nanos(s.period),
            should_render: s.kept.wants.into(),
        })
    };
    sys::Result::SUCCESS
}

/// A frame is let go of [`AHEAD`] before it is seen.
unsafe extern "system" fn time_of_counter(_: sys::Instance, _: *const i64, out: *mut Time) -> sys::Result {
    script!("xrConvertWin32PerformanceCounterToTimeKHR", inner, s);
    unsafe { out.write(Time::from_nanos(s.kept.now - AHEAD)) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn counter_of_time(_: sys::Instance, _: Time, _: *mut i64) -> sys::Result {
    sys::Result::ERROR_FUNCTION_UNSUPPORTED
}

unsafe extern "system" fn begin_frame(_: sys::Session, _: *const sys::FrameBeginInfo) -> sys::Result {
    script!("xrBeginFrame", inner, s);
    let Some(waited) = s.kept.waited.take() else {
        return s.kept.refuse("a frame is begun that was not waited for".into(), sys::Result::ERROR_CALL_ORDER_INVALID);
    };
    if s.kept.begun.replace(waited).is_some() {
        s.kept.wrong.push("a frame is begun before the last was handed in".into());
        return sys::Result::FRAME_DISCARDED;
    }
    sys::Result::SUCCESS
}

unsafe extern "system" fn end_frame(_: sys::Session, info: *const sys::FrameEndInfo) -> sys::Result {
    script!("xrEndFrame", inner, s);
    let info = unsafe { &*info };
    let Some(begun) = s.kept.begun.take() else {
        return s.kept.refuse("a frame is handed in that was not begun".into(), sys::Result::ERROR_CALL_ORDER_INVALID);
    };
    if info.display_time.as_nanos() != begun || info.environment_blend_mode != EnvironmentBlendMode::OPAQUE {
        s.kept.wrong.push(format!("the frame of {begun} is handed in for {} with {:?}", info.display_time.as_nanos(), info.environment_blend_mode));
    }
    if s.kept.chains.values().any(|c| c.acquired.is_some()) {
        s.kept.wrong.push("a frame is handed in while an image is still being filled".into());
    }
    if !s.kept.wants && info.layer_count != 0 {
        s.kept.wrong.push("a frame that will not be seen has something in it".into());
    }
    s.kept.missed = s.late_after.is_some_and(|most| s.kept.let_go.unwrap().elapsed() > most);
    let (looks, wrong) = (s.looks, s.kept.wrong.len());
    let layers = (0..info.layer_count as usize).filter_map(|i| s.kept.layer(unsafe { *info.layers.add(i) }, looks)).collect();
    s.kept.frames.push(Frame { time: info.display_time, layers });
    inner.moved.notify_all();
    if s.kept.wrong.len() > wrong {
        return sys::Result::ERROR_LAYER_INVALID;
    }
    sys::Result::SUCCESS
}

unsafe extern "system" fn locate_space(space: sys::Space, base: sys::Space, at: Time, out: *mut sys::SpaceLocation) -> sys::Result {
    script!("xrLocateSpace", inner, s);
    if space.into_raw() != s.kept.viewer {
        return s.kept.refuse("something else than the head is looked for".into(), sys::Result::ERROR_HANDLE_INVALID);
    }
    s.kept.looked_for(base, at);
    unsafe { out.write(sys::SpaceLocation { ty: sys::SpaceLocation::TYPE, next: std::ptr::null_mut(), location_flags: s.tracking.flags(), pose: s.head }) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn locate_views(_: sys::Session, info: *const sys::ViewLocateInfo, state: *mut sys::ViewState, room: u32, count: *mut u32, out: *mut sys::View) -> sys::Result {
    script!("xrLocateViews", inner, s);
    let info = unsafe { &*info };
    if info.view_configuration_type != sys::ViewConfigurationType::PRIMARY_STEREO {
        return s.kept.refuse("the eyes of something else than a headset are looked for".into(), sys::Result::ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED);
    }
    s.kept.looked_for(info.space, info.display_time);
    // The bits are the same as those of a space.
    let view_state_flags = sys::ViewStateFlags::from_raw(s.tracking.flags().into_raw());
    let views = [0, 1].map(|e| sys::View { ty: sys::View::TYPE, next: std::ptr::null_mut(), pose: pose::within(&s.head, &eyes()[e]), fov: FOV[e] });
    unsafe {
        state.write(sys::ViewState { ty: sys::ViewState::TYPE, next: std::ptr::null_mut(), view_state_flags });
        answer(&views, room, count, out)
    }
}

unsafe extern "system" fn poll_event(_: sys::Instance, out: *mut sys::EventDataBuffer) -> sys::Result {
    script!("xrPollEvent", inner, s);
    let Some(said) = s.kept.says.pop_front() else {
        s.kept.asked_in_vain = true;
        inner.moved.notify_all();
        return sys::Result::EVENT_UNAVAILABLE;
    };
    let session = sys::Session::from_raw(s.kept.alive.iter().find(|(_, k)| **k == "session").map_or(0, |(h, _)| *h));
    let next = std::ptr::null();
    // SAFETY: the buffer is longer than any event.
    unsafe {
        match said {
            Said::State(state) => {
                s.kept.state = Some(state);
                out.cast::<sys::EventDataSessionStateChanged>().write(sys::EventDataSessionStateChanged {
                    ty: sys::EventDataSessionStateChanged::TYPE,
                    next,
                    session,
                    state,
                    time: Time::from_nanos(s.kept.now),
                });
            }
            Said::Moved { at, to } => out.cast::<sys::EventDataReferenceSpaceChangePending>().write(sys::EventDataReferenceSpaceChangePending {
                ty: sys::EventDataReferenceSpaceChangePending::TYPE,
                next,
                session,
                reference_space_type: sys::ReferenceSpaceType::LOCAL,
                change_time: at,
                pose_valid: to.is_some().into(),
                pose_in_previous_space: to.unwrap_or_default(),
            }),
            Said::InstanceLost => out.cast::<sys::EventDataInstanceLossPending>().write(sys::EventDataInstanceLossPending {
                ty: sys::EventDataInstanceLossPending::TYPE,
                next,
                loss_time: Time::from_nanos(s.kept.now),
            }),
            Said::EventsLost(lost_event_count) => {
                out.cast::<sys::EventDataEventsLost>().write(sys::EventDataEventsLost { ty: sys::EventDataEventsLost::TYPE, next, lost_event_count })
            }
        }
    }
    sys::Result::SUCCESS
}

unsafe extern "system" fn get_display_refresh_rate(_: sys::Session, out: *mut f32) -> sys::Result {
    script!("xrGetDisplayRefreshRateFB", inner, s);
    unsafe { out.write(s.rate.expect("only asked where it is offered")) };
    sys::Result::SUCCESS
}

unsafe extern "system" fn unused() -> sys::Result {
    sys::Result::ERROR_FUNCTION_UNSUPPORTED
}

unsafe extern "system" fn get_instance_proc_addr(_: sys::Instance, name: *const c_char, out: *mut Option<pfn::VoidFunction>) -> sys::Result {
    // SAFETY: NUL-terminated.
    let name = unsafe { CStr::from_ptr(name) }.to_str().expect("OpenXR's names are ASCII");
    macro_rules! named {
        ($($text:literal => $function:ident as $kind:ident,)*) => {
            match name {
                $($text => $function as pfn::$kind as *const c_void,)*
                _ => unused as unsafe extern "system" fn() -> sys::Result as *const c_void,
            }
        };
    }
    let function = named! {
        "xrEnumerateApiLayerProperties" => enumerate_api_layer_properties as EnumerateApiLayerProperties,
        "xrEnumerateInstanceExtensionProperties" => enumerate_instance_extension_properties as EnumerateInstanceExtensionProperties,
        "xrCreateInstance" => create_instance as CreateInstance,
        "xrDestroyInstance" => destroy_instance as DestroyInstance,
        "xrGetDisplayRefreshRateFB" => get_display_refresh_rate as GetDisplayRefreshRateFB,
        "xrGetInstanceProperties" => get_instance_properties as GetInstanceProperties,
        "xrGetSystem" => get_system as GetSystem,
        "xrGetSystemProperties" => get_system_properties as GetSystemProperties,
        "xrGetD3D11GraphicsRequirementsKHR" => get_graphics_requirements as GetD3D11GraphicsRequirementsKHR,
        "xrEnumerateViewConfigurationViews" => enumerate_views as EnumerateViewConfigurationViews,
        "xrEnumerateEnvironmentBlendModes" => enumerate_blend_modes as EnumerateEnvironmentBlendModes,
        "xrCreateSession" => create_session as CreateSession,
        "xrDestroySession" => destroy_session as DestroySession,
        "xrBeginSession" => begin_session as BeginSession,
        "xrEndSession" => end_session as EndSession,
        "xrRequestExitSession" => request_exit_session as RequestExitSession,
        "xrCreateReferenceSpace" => create_reference_space as CreateReferenceSpace,
        "xrDestroySpace" => destroy_space as DestroySpace,
        "xrEnumerateSwapchainFormats" => enumerate_swapchain_formats as EnumerateSwapchainFormats,
        "xrCreateSwapchain" => create_swapchain as CreateSwapchain,
        "xrDestroySwapchain" => destroy_swapchain as DestroySwapchain,
        "xrEnumerateSwapchainImages" => enumerate_swapchain_images as EnumerateSwapchainImages,
        "xrAcquireSwapchainImage" => acquire_swapchain_image as AcquireSwapchainImage,
        "xrWaitSwapchainImage" => wait_swapchain_image as WaitSwapchainImage,
        "xrReleaseSwapchainImage" => release_swapchain_image as ReleaseSwapchainImage,
        "xrConvertWin32PerformanceCounterToTimeKHR" => time_of_counter as ConvertWin32PerformanceCounterToTimeKHR,
        "xrConvertTimeToWin32PerformanceCounterKHR" => counter_of_time as ConvertTimeToWin32PerformanceCounterKHR,
        "xrWaitFrame" => wait_frame as WaitFrame,
        "xrBeginFrame" => begin_frame as BeginFrame,
        "xrEndFrame" => end_frame as EndFrame,
        "xrLocateSpace" => locate_space as LocateSpace,
        "xrLocateViews" => locate_views as LocateViews,
        "xrPollEvent" => poll_event as PollEvent,
    };
    // SAFETY: a function's address. HeadStart calls each as what its name says it is.
    unsafe { out.write(Some(std::mem::transmute::<*const c_void, pfn::VoidFunction>(function))) };
    sys::Result::SUCCESS
}
