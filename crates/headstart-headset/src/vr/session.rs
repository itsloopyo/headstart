// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! One go at the headset: from the runtime's instance to the session's end.

use std::collections::{BTreeMap, VecDeque};
use std::f32::consts::FRAC_PI_2;
use std::time::{Duration, Instant};

use openxr::sys;
use openxr::{
    ApplicationInfo, CompositionLayerBase, CompositionLayerFlags, CompositionLayerProjection, CompositionLayerProjectionView, CompositionLayerQuad, Entry, EnvironmentBlendMode, Event, EventDataBuffer,
    Extent2Df, Extent2Di, ExtensionSet, EyeVisibility, FormFactor, Fovf, FrameStream, FrameWaiter, Instance, Offset2Di, Posef, Rect2Di, ReferenceSpaceType, SessionState, Space, SpaceLocationFlags,
    Swapchain, SwapchainCreateFlags, SwapchainCreateInfo, SwapchainSubImage, SwapchainUsageFlags, SystemId, Time, Vector3f, Version, ViewConfigurationType, ViewStateFlags, D3D11,
};
use windows::core::Interface;
use windows::Win32::Graphics::Direct3D11::ID3D11Texture2D;
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

use super::card::Card;
use super::gpu::Gpu;
use super::notice;
use super::pace::{wait_for, Steps, Tally, Wait};
use super::panel::{Panel, Way};
use super::share::{self, Eye, Shared, View, ViewBlock};
use super::size::{self, Automatic, Goal, Resolution};
use super::stand::Stand;
use super::upscale::Upscaler;
use super::{pose, Keeper, State, HUD_DISTANCE, HUD_WIDTH};
use crate::picture::{self, Block};
use crate::screen::{DISTANCE, WIDTH};

/// How long the runtime is given between two looks for what is not there.
pub(super) const RETRY: Duration = Duration::from_secs(3);
/// A runtime that has had no headset for this long is let go of and loaded again: the player may
/// have chosen another as this PC's.
const ANEW: Duration = Duration::from_secs(30);
/// How often the runtime is asked for news while it wants no frames.
const LOOK_EVERY: Duration = Duration::from_millis(20);
/// How many millimetres the player's eyes go up or down in a second once the setting is changed: all of it is a third of one.
const RAISED_IN_A_SECOND: f32 = 900.0;
/// How often the runtime is asked for the headset's rate, which the player may change in the headset.
const RATE_EVERY: Duration = Duration::from_secs(1);
/// How long the runtime is given to end the session in its own way once HeadStart stops.
const LEAVE_WITHIN: Duration = Duration::from_secs(1);
/// How many views are remembered, for the pictures drawn from them. A HUD is laid out by the view of the game's frame
/// before, and a slow game can be more than a hundred views behind.
const VIEWS: usize = 256;
/// In the runtime's time, nanoseconds. A game whose frame count has stood still this long gives way
/// to one whose does not. With none there, its last picture stays up: it may be loading.
const STILL: i64 = 2_000_000_000;
/// The same for the game in front, which is no longer the only one told of the headset then. It may load for long.
const HANGS: i64 = 20_000_000_000;
/// Likewise, from a picture that could not be taken to the next try.
const AGAIN: i64 = 1_000_000_000;
/// How often a picture is looked at again for being the newest before it is left for the next frame.
const HOLD_TRIES: usize = 8;
/// No headset's frame is longer, whatever its runtime says.
const LONGEST_FRAME: i64 = 50_000_000;
/// A game that has shown nothing new for this many of the headset's frames is not waited for.
const KEEPS_UP: i64 = 3;
/// For so long after a game is asked for pictures of another size a flat one of its is left out, and what was round the player
/// stays there: an engine has no eyes to show while it makes the new ones. The game itself waits for half a second of this, to
/// see that the size stays (kSizeMs in vr_view.h).
const RESIZING: i64 = 2_500_000_000;
const STEREO: ViewConfigurationType = ViewConfigurationType::PRIMARY_STEREO;

/// Why there is no session, or none any more.
#[derive(Debug)]
pub(super) enum Ended {
    /// HeadStart was told to stop.
    Stopped,
    NoRuntime,
    NoHeadset,
    /// The runtime, the headset or the graphics card went away, and may be back.
    Lost(String),
    /// The player closed HeadStart in the headset's own menu.
    Closed,
    /// No game has had a picture for long.
    Deserted,
    /// The runtime calls the session visible and has long wanted no pictures. `tracked` says
    /// whether the headset was all the while.
    Unseen {
        tracked: bool,
    },
    Failed(String),
}

pub(super) fn ended(what: &'static str) -> impl Fn(sys::Result) -> Ended {
    move |e| match e {
        sys::Result::ERROR_RUNTIME_UNAVAILABLE => Ended::NoRuntime,
        sys::Result::ERROR_FORM_FACTOR_UNAVAILABLE => Ended::NoHeadset,
        sys::Result::ERROR_SESSION_LOST | sys::Result::ERROR_INSTANCE_LOST => Ended::Lost(format!("{what}: {e:?}")),
        _ => Ended::Failed(format!("{what}: {e:?}")),
    }
}

/// Looks for the headset, and has the player in it until that ends. `seen` is told for how long at
/// a stretch the runtime wanted pictures.
pub(super) fn visit(keeper: &mut Keeper, entry: Entry, seen: &mut Duration) -> Ended {
    match find(keeper, entry) {
        Ok(Some(mut session)) => {
            let why = session.run(seen);
            if matches!(why, Ended::Stopped | Ended::Deserted | Ended::Unseen { .. }) {
                session.leave();
            }
            why
        }
        Ok(None) => Ended::Stopped,
        Err(why) => why,
    }
}

/// None once HeadStart is to stop.
fn find<'a>(keeper: &'a mut Keeper, entry: Entry) -> Result<Option<Session<'a>>, Ended> {
    let offered = entry.enumerate_extensions().map_err(ended("xrEnumerateInstanceExtensionProperties"))?;
    let mut wanted = ExtensionSet::default();
    wanted.khr_d3d11_enable = true;
    if !offered.khr_d3d11_enable {
        return Err(Ended::Failed("the OpenXR runtime takes no pictures from Direct3D 11".into()));
    }
    wanted.khr_win32_convert_performance_counter_time = offered.khr_win32_convert_performance_counter_time;
    wanted.fb_display_refresh_rate = offered.fb_display_refresh_rate;
    let app = ApplicationInfo { application_name: "HeadStart", application_version: 1, engine_name: "HeadStart", engine_version: 1, api_version: Version::new(1, 0, 0) };
    let instance = entry.create_instance(&app, &wanted, &[], &()).map_err(ended("xrCreateInstance"))?;
    let runtime = instance.properties().map_err(ended("xrGetInstanceProperties"))?;
    keeper.once(format!("vr: the OpenXR runtime is {} {}", runtime.runtime_name, runtime.runtime_version));
    keeper.once(match entry.enumerate_layers() {
        Ok(layers) if layers.is_empty() => "vr: no OpenXR API layers are installed".into(),
        Ok(layers) => format!("vr: the OpenXR API layers installed: {}", layers.iter().map(|l| l.layer_name.as_str()).collect::<Vec<_>>().join(", ")),
        Err(e) => format!("vr: the OpenXR API layers could not be listed: {e:?}"),
    });
    let since = Instant::now();
    let system = loop {
        match instance.system(FormFactor::HEAD_MOUNTED_DISPLAY).map_err(ended("xrGetSystem")) {
            Ok(system) => break system,
            Err(Ended::NoHeadset) if since.elapsed() < ANEW => keeper.tell(State::NoHeadset),
            Err(why) => return Err(why),
        }
        if !keeper.pause(RETRY) {
            return Ok(None);
        }
        if keeper.deserted().is_some() {
            return Err(Ended::Deserted);
        }
    };
    let session = Session::new(keeper, instance, system)?;
    #[cfg(feature = "proton")]
    session.keeper.shared.startup.lock().unwrap().begin(&runtime.runtime_name);
    Ok(Some(session))
}

/// A swapchain, and the size of its images.
struct Chain {
    // Let go of before the swapchain they belong to.
    images: Vec<ID3D11Texture2D>,
    swapchain: Swapchain<D3D11>,
    size: (u32, u32),
}

impl Chain {
    fn new(session: &openxr::Session<D3D11>, size: (u32, u32)) -> openxr::Result<Chain> {
        let swapchain = session.create_swapchain(&SwapchainCreateInfo {
            create_flags: SwapchainCreateFlags::EMPTY,
            usage_flags: SwapchainUsageFlags::COLOR_ATTACHMENT | SwapchainUsageFlags::SAMPLED | SwapchainUsageFlags::TRANSFER_DST,
            // What a game shows is meant for a monitor, and is copied here bit by bit.
            format: DXGI_FORMAT_R8G8B8A8_UNORM_SRGB.0 as u32,
            sample_count: 1,
            width: size.0,
            height: size.1,
            face_count: 1,
            array_size: 1,
            mip_count: 1,
        })?;
        // SAFETY: the runtime's own textures, there for as long as the swapchain.
        let images = swapchain.enumerate_images()?.iter().map(|raw| unsafe { ID3D11Texture2D::from_raw_borrowed(raw) }.expect("the runtime names each image").clone()).collect();
        Ok(Chain { images, swapchain, size })
    }

    fn fill(&mut self, gpu: &Gpu, from: &ID3D11Texture2D) -> openxr::Result<()> {
        let image = self.swapchain.acquire_image()?;
        self.swapchain.wait_image(openxr::Duration::INFINITE)?;
        gpu.copy(from, &self.images[image as usize]);
        self.swapchain.release_image()
    }

    /// The part of the last image filled that is `width` wide from `x` on.
    fn part(&self, x: u32, width: u32) -> SwapchainSubImage<'_, D3D11> {
        let rect = Rect2Di { offset: Offset2Di { x: x as i32, y: 0 }, extent: Extent2Di { width: width as i32, height: self.size.1 as i32 } };
        SwapchainSubImage::new().swapchain(&self.swapchain).image_array_index(0).image_rect(rect)
    }

    fn eye(&self, eye: u32) -> SwapchainSubImage<'_, D3D11> {
        let width = self.size.0 / 2;
        self.part(eye * width, width)
    }

    /// `width` metres wide, and as high as makes `across` pixels as wide as they are high.
    fn metres(&self, width: f32, across: u32) -> Extent2Df {
        Extent2Df { width, height: width * self.size.1 as f32 / across as f32 }
    }
}

/// How large a game is asked to draw each eye.
#[derive(Default)]
pub(super) struct Asked {
    size: (u32, u32),
    /// When that was last other than before.
    changed: Option<Time>,
    /// None where the player has said how large.
    automatic: Option<Automatic>,
    /// Automatic leaves it at all of the size.
    full: bool,
    /// The player sits in it, and is not raised.
    seated: bool,
    /// How many millimetres higher than it is it was last told the head is, and when.
    raised: Option<(f32, Time)>,
}

impl Asked {
    /// How many millimetres to raise the player by at `now`, on the way to `to`: a setting that is changed is not a jump
    /// in what they see. A game that is new begins there.
    fn raise(&mut self, to: f32, now: Time) -> u16 {
        let raised = self.raised.map_or(to, |(was, at)| {
            let most = RAISED_IN_A_SECOND * ((now - at).as_nanos().max(0) as f32 / 1e9);
            was + (to - was).clamp(-most, most)
        });
        self.raised = Some((raised, now));
        raised.round() as u16
    }
}

/// A frame of the headset's.
struct Begun {
    /// When the runtime let HeadStart go on with it, by the PC's clock.
    at: Instant,
    /// How long before it will be seen that was, in nanoseconds, where the runtime can tell.
    ahead: Option<i64>,
    /// When it will be seen.
    now: Time,
    /// From one to the next, in nanoseconds.
    period: i64,
    /// The runtime wants a picture in it.
    wanted: bool,
}

/// A View a game was given.
#[derive(Clone, Copy)]
struct Given {
    id: u64,
    /// When it was to be seen, which tells what the poses count from after that has moved.
    time: Time,
    /// Where the eyes were, as the runtime gave them.
    eyes: [Posef; 2],
    /// Where the HUD's panel was.
    panel: Posef,
}

/// The picture in the swapchains.
struct Shown {
    pid: u32,
    frames: u64,
    follows: bool,
    /// None is a flat picture.
    world: Option<Placed>,
}

struct Placed {
    from: Given,
    fov: [Fovf; 2],
    /// What the HUD was laid out by, where there is one.
    hud: Option<Given>,
}

/// `local` counts from elsewhere, as the runtime has said.
struct Move {
    at: Time,
    /// Where it is then from where it was, if that is known.
    to: Option<Posef>,
    /// The last View given before HeadStart heard of it.
    after: u64,
}

/// A game's picture as last read, and when its frame count last moved.
struct Seen {
    shared: Shared,
    moved: Time,
}

impl Seen {
    fn still(&self, now: Time) -> bool {
        (now - self.moved).as_nanos() >= STILL
    }
}

/// The session is visible, and the runtime wants no pictures. The PC's own clock tells how long:
/// that of a runtime which has lost its headset may stand still.
struct Unseen {
    since: Instant,
    /// The headset was, all the while.
    tracked: bool,
}

struct Session<'a> {
    keeper: &'a mut Keeper,
    // The games are told first that VR is not up any more.
    views: BTreeMap<u32, Option<ViewBlock>>,
    wide: Option<Chain>,
    hud: Option<Chain>,
    /// What the player was last told of a game with no picture.
    notice: Option<(String, Chain)>,
    /// What every pose here counts from. The runtime moves it when the player recentres there.
    local: Space,
    viewer: Space,
    stream: FrameStream<D3D11>,
    waiter: FrameWaiter,
    session: openxr::Session<D3D11>,
    instance: Instance,
    gpu: Gpu,
    /// None where its shaders cannot be made.
    upscaler: Option<Upscaler>,
    /// How large the game's last picture was.
    taken: (u32, u32),
    events: EventDataBuffer,
    blend: EnvironmentBlendMode,
    state: SessionState,
    /// Between the session's begin and its end, when the runtime takes frames.
    running: bool,
    /// Whether it wants pictures in them, and since when.
    wanted: (bool, Instant),
    unseen: Option<Unseen>,
    /// When a game was last seen in the headset, or would have been. Once that is long ago, the
    /// games are told that VR is not up: the player has turned to the monitor or a head tracker.
    looked: Option<Instant>,
    /// Moves of `local` to come.
    moves: Vec<Move>,
    /// LOCAL is usable after the first tracked view, and again after a runtime reset.
    located: bool,
    stand: Stand,
    /// What a pose is said to be while the headset is tracked. Any other may be made up: the
    /// runtime's guess, or where the headset was last.
    tracked: SpaceLocationFlags,
    /// Whether the runtime is tracking the head in the current frame.
    tracking: bool,
    /// Its size is what the headset asks for. Each game is told its own.
    view: View,
    goal: Goal,
    /// The headset's rate where the runtime says it, and when it was asked.
    rate: (Option<f32>, Option<Instant>),
    luid: openxr::sys::platform::LUID,
    /// There once a size was left to HeadStart. None inside is a PC that has no thread for it.
    card: Option<Option<Card>>,
    given: VecDeque<Given>,
    /// The HUD's panel, and the time it is there.
    panel: (Panel, Time),
    /// Where the player looked when that was last to be told.
    looks: Way,
    seen: BTreeMap<u32, Seen>,
    shown: Option<Shown>,
    /// The runtime can say what the time is.
    tells_time: bool,
    steps: Steps,
    wait: Wait,
    /// Of each game that was shown.
    tallies: BTreeMap<u32, Tally>,
    /// Since when every picture has been drawn from a View that is not known here.
    unknown: Option<Time>,
    again: Option<Time>,
    /// Why there is no picture although a game has one.
    refused: Option<State>,
}

impl Drop for Session<'_> {
    fn drop(&mut self) {
        self.views.clear();
        self.unshow();
        for line in self.tallies.iter().filter_map(|(pid, tally)| tally.said(*pid)).chain(self.wait.said()) {
            self.keeper.log(&line);
        }
    }
}

impl<'a> Session<'a> {
    fn new(keeper: &'a mut Keeper, instance: Instance, system: SystemId) -> Result<Session<'a>, Ended> {
        let headset = instance.system_properties(system).map_err(ended("xrGetSystemProperties"))?;
        keeper.once(format!("vr: the headset is {}", headset.system_name));
        let mut tracked = SpaceLocationFlags::ORIENTATION_TRACKED;
        if headset.tracking_properties.position_tracking {
            tracked |= SpaceLocationFlags::POSITION_TRACKED;
        }
        let needs = instance.graphics_requirements::<D3D11>(system).map_err(ended("xrGetD3D11GraphicsRequirementsKHR"))?;
        let gpu = Gpu::on(needs.adapter_luid, needs.min_feature_level).map_err(Ended::Failed)?;
        let upscaler = match Upscaler::new(&gpu.device) {
            Ok(upscaler) => Some(upscaler),
            Err(why) => {
                gpu.there().map_err(Ended::Lost)?;
                keeper.once(format!("vr: there is no FSR 1, so a game's pictures are shown at their own size: {why}"));
                None
            }
        };
        let views = instance.enumerate_view_configuration_views(system, STEREO).map_err(ended("xrEnumerateViewConfigurationViews"))?;
        let size = views.iter().fold((0, 0), |(w, h), v| (w.max(v.recommended_image_rect_width), h.max(v.recommended_image_rect_height)));
        let blends = instance.enumerate_environment_blend_modes(system, STEREO).map_err(ended("xrEnumerateEnvironmentBlendModes"))?;
        let blend = blends.iter().copied().find(|b| *b == EnvironmentBlendMode::OPAQUE).or(blends.first().copied()).ok_or_else(|| Ended::Failed("the OpenXR runtime names no way to blend with what is around".into()))?;
        let info = openxr::d3d::SessionCreateInfoD3D11 { device: gpu.device.as_raw() };
        // SAFETY: the device is on the card the runtime asked for and is kept until the session
        // has been destroyed. Only this thread uses it.
        let (session, waiter, stream) = unsafe { instance.create_session_with_guard::<D3D11>(system, &info, Box::new(gpu.device.clone())) }.map_err(ended("xrCreateSession"))?;
        let formats = session.enumerate_swapchain_formats().map_err(ended("xrEnumerateSwapchainFormats"))?;
        if !formats.contains(&(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB.0 as u32)) {
            return Err(Ended::Failed(format!("the OpenXR runtime takes no R8G8B8A8_UNORM_SRGB pictures, only DXGI formats {formats:?}")));
        }
        let space = |kind| session.create_reference_space(kind, Posef::IDENTITY).map_err(ended("xrCreateReferenceSpace"));
        let (local, viewer) = (space(ReferenceSpaceType::LOCAL)?, space(ReferenceSpaceType::VIEW)?);
        // By this session's clock from now on, which may be another runtime's.
        keeper.asked.retain(|pid, _| picture::runs(*pid));
        for asked in keeper.asked.values_mut() {
            asked.changed = None;
        }
        let tells_time = instance.exts().khr_win32_convert_performance_counter_time.is_some();
        Ok(Session {
            keeper,
            views: BTreeMap::new(),
            wide: None,
            hud: None,
            notice: None,
            local,
            viewer,
            stream,
            waiter,
            session,
            instance,
            gpu,
            upscaler,
            taken: (0, 0),
            events: EventDataBuffer::new(),
            blend,
            state: SessionState::IDLE,
            running: false,
            wanted: (false, Instant::now()),
            unseen: None,
            looked: None,
            moves: Vec::new(),
            located: false,
            stand: Stand::default(),
            tracked,
            tracking: false,
            view: View::unknown(size),
            goal: Goal::default(),
            rate: (None, None),
            luid: needs.adapter_luid,
            card: None,
            given: VecDeque::with_capacity(VIEWS),
            panel: (Panel::default(), Time::from_nanos(0)),
            looks: Way::default(),
            seen: BTreeMap::new(),
            shown: None,
            tells_time,
            steps: Steps::default(),
            wait: Wait::new(),
            tallies: BTreeMap::new(),
            unknown: None,
            again: None,
            refused: None,
        })
    }

    fn run(&mut self, seen: &mut Duration) -> Ended {
        loop {
            if self.keeper.stopping() {
                return Ended::Stopped;
            }
            if self.keeper.deserted().is_some() {
                return Ended::Deserted;
            }
            self.keeper.back(Some(Instant::now()));
            if let Err(why) = self.hear() {
                return why;
            }
            if self.running {
                let done = self.frame();
                if self.wanted.0 {
                    *seen = self.wanted.1.elapsed().max(*seen);
                }
                if let Err(why) = done {
                    return why;
                }
            } else {
                self.keeper.tell(State::Resting);
                self.keeper.pause(LOOK_EVERY);
            }
        }
    }

    /// Ends a session that runs in the way the runtime asks for: it is told, and given frames with
    /// nothing in them until it has agreed.
    fn leave(&mut self) {
        self.views.clear();
        if !self.running {
            return;
        }
        let until = Instant::now() + LEAVE_WITHIN;
        let mut end = || {
            self.session.request_exit().map_err(ended("xrRequestExitSession"))?;
            while self.running && Instant::now() < until {
                self.hear()?;
                if self.running {
                    let Begun { now, .. } = self.begin()?;
                    self.stream.end(now, self.blend, &[]).map_err(ended("xrEndFrame"))?;
                }
            }
            Ok(())
        };
        match end() {
            // The last thing the runtime says of a session it was asked to end.
            Ok(()) | Err(Ended::Closed) => {}
            Err(why) => self.keeper.log(&format!("vr: the session did not end as it should: {why:?}")),
        }
    }

    /// What the runtime has to say.
    fn hear(&mut self) -> Result<(), Ended> {
        while let Some(event) = self.instance.poll_event(&mut self.events).map_err(ended("xrPollEvent"))? {
            match event {
                Event::SessionStateChanged(change) => {
                    let state = change.state();
                    if state != self.state {
                        #[cfg(feature = "proton")]
                        self.keeper.shared.startup.lock().unwrap().focus_changed(state == SessionState::FOCUSED, state == SessionState::VISIBLE, Instant::now());
                        self.keeper.log(&format!("vr: the session is {state:?}"));
                    }
                    self.state = state;
                    match state {
                        SessionState::READY if !self.running => {
                            self.session.begin(STEREO).map_err(ended("xrBeginSession"))?;
                            self.running = true;
                        }
                        SessionState::STOPPING if self.running => {
                            self.running = false;
                            self.steps.stop();
                            (self.wanted, self.unseen, self.looked) = ((false, Instant::now()), None, None);
                            self.views.clear();
                            self.unshow();
                            self.session.end().map_err(ended("xrEndSession"))?;
                        }
                        SessionState::LOSS_PENDING => return Err(Ended::Lost("the runtime says that the session is about to be lost".into())),
                        SessionState::EXITING => return Err(Ended::Closed),
                        _ => {}
                    }
                }
                Event::InstanceLossPending(_) => return Err(Ended::Lost("the runtime says that it is about to go away".into())),
                Event::ReferenceSpaceChangePending(change) if change.reference_space_type() == ReferenceSpaceType::LOCAL => {
                    self.moves.push(Move { at: change.change_time(), to: change.pose_valid().then(|| change.pose_in_previous_space()), after: self.view.id });
                }
                Event::EventsLost(lost) => {
                    let line = format!("vr: the OpenXR runtime dropped {} events before HeadStart could read them", lost.lost_event_count());
                    self.keeper.log(&line);
                }
                _ => {}
            }
        }
        Ok(())
    }

    /// Waits for the headset's next frame and begins it.
    fn begin(&mut self) -> Result<Begun, Ended> {
        let frame = self.waiter.wait().map_err(ended("xrWaitFrame"))?;
        let at = Instant::now();
        let ahead = if self.tells_time { self.instance.now().ok().map(|woke| frame.predicted_display_time.as_nanos() - woke.as_nanos()) } else { None };
        self.stream.begin().map_err(ended("xrBeginFrame"))?;
        Ok(Begun { at, ahead, now: frame.predicted_display_time, period: frame.predicted_display_period.as_nanos().clamp(0, LONGEST_FRAME), wanted: frame.should_render })
    }

    fn visible(&self) -> bool {
        self.state == SessionState::VISIBLE || self.focused()
    }

    /// The headset is in use, with no menu of its own in front.
    fn focused(&self) -> bool {
        self.state == SessionState::FOCUSED
    }

    /// Follows whether the runtime wants pictures.
    fn watch(&mut self, wanted: bool) {
        if wanted != self.wanted.0 {
            self.wanted = (wanted, Instant::now());
            self.keeper.log(if wanted { "vr: the runtime wants pictures" } else { "vr: the runtime wants no pictures" });
        }
        if wanted && self.visible() {
            self.looked = Some(Instant::now());
        }
        if wanted || !self.visible() {
            self.unseen = None;
            return;
        }
        let unseen = self.unseen.get_or_insert_with(|| Unseen { since: Instant::now(), tracked: true });
        unseen.tracked &= self.tracking;
    }

    fn frame(&mut self) -> Result<(), Ended> {
        let Begun { at, ahead, now, period, wanted } = self.begin()?;
        let step = self.steps.next(now.as_nanos(), wanted);
        if let Some(step) = step {
            if let Some(ahead) = ahead {
                self.wait.ahead(ahead);
            }
            if let Some(line) = self.wait.next(step, period) {
                self.keeper.log(&line);
            }
        } else {
            self.tallies.values_mut().for_each(Tally::away);
        }
        // Asked for only now, so that what was asked while the runtime waited is in this frame.
        let games = self.keeper.asked();
        self.follow_moves(now);
        self.look(now)?;
        self.watch(wanted);
        self.tell(now, &games);
        let mut newest = self.newest(now, &games);
        let mut to_come = false;
        if wanted && self.located {
            let until = at + self.wait.most(Duration::from_nanos(period as u64));
            let there = || {
                newest = self.newest(now, &games);
                Ok(!self.is_to_come(now, period, newest)?)
            };
            to_come = wait_for(until, Instant::now, there, std::thread::sleep)?;
        }
        self.wait.looked(to_come);
        let (mut counted, mut is_new) = (None, false);
        if let Some((pid, newest)) = newest.filter(|_| wanted && self.located) {
            let before = self.shown.as_ref().map(|s| (s.pid, s.frames));
            self.take(now, pid, newest)?;
            if !self.seen[&pid].still(now) {
                let new = self.shown.as_ref().is_some_and(|s| s.pid == pid && before != Some((pid, s.frames)));
                self.tallies.entry(pid).or_default().frame(step.unwrap_or(period), newest.both.frames, new);
                counted = Some(pid);
                is_new = new;
            }
        }
        self.fit(step, period, counted, is_new);
        self.tallies.iter_mut().filter(|(pid, _)| Some(**pid) != counted).for_each(|(_, tally)| tally.away());
        let notice = if newest.is_none() && wanted && self.located && self.visible() { self.tell_player()? } else { None };
        self.end(now, wanted, notice.is_some())?;
        if self.tracking && self.located && self.visible() && self.shown.as_ref().is_some_and(|s| s.world.is_some()) {
            let [l, r] = self.view.eyes.map(|e| e.from_head.position);
            let apart = ((l.x - r.x).powi(2) + (l.y - r.y).powi(2) + (l.z - r.z).powi(2)).sqrt();
            if let Some(line) = self.stand.at(now.as_nanos(), self.view.head.position, apart) {
                self.keeper.log(&line);
            }
        }
        let patience = self.keeper.patience;
        let unseen = self.unseen.as_ref().map(|u| (u.since.elapsed(), u.tracked)).filter(|(long, _)| *long >= patience.unseen);
        self.keeper.tell(match &self.shown {
            _ if !self.visible() => State::Resting,
            _ if unseen.is_some() => State::Unseen,
            _ if !self.located && newest.is_some() => State::Untracked,
            Some(Shown { pid, world: Some(_), .. }) => State::Inside(*pid),
            Some(Shown { pid, follows: true, .. }) => State::Flat(*pid),
            Some(Shown { pid, .. }) => State::OnScreen(*pid),
            None => notice.map(State::NoPicture).or(self.refused.clone()).unwrap_or(State::Waiting),
        });
        match unseen {
            Some((long, tracked)) if !tracked || long >= patience.covered => Err(Ended::Unseen { tracked }),
            _ => Ok(()),
        }
    }

    /// Puts everything that counts from `local` right, where the runtime has moved that by `now`.
    fn follow_moves(&mut self, now: Time) {
        let nanos = now.as_nanos();
        let (past, to_come) = std::mem::take(&mut self.moves).into_iter().partition(|m| m.at.as_nanos() <= nanos);
        self.moves = to_come;
        for Move { at, to, after } in past {
            self.panel.0 = Panel::default();
            self.stand = Stand::default();
            self.located = false;
            let before = |time: Time| time.as_nanos() < at.as_nanos();
            let Some(moved) = to else {
                // It may be told of late, and what was located until then have counted from either
                // place, whatever time it was for.
                let nowhere = |g: &Given| g.id <= after || before(g.time);
                self.given.retain(|g| !nowhere(g));
                if self.shown.as_ref().and_then(|s| s.world.as_ref()).is_some_and(|w| nowhere(&w.from)) {
                    self.unshow();
                }
                continue;
            };
            let shown = self.shown.as_mut().and_then(|s| s.world.as_mut()).into_iter().flat_map(|w| std::iter::once(&mut w.from).chain(&mut w.hud));
            for given in self.given.iter_mut().chain(shown).filter(|g| before(g.time)) {
                given.eyes = given.eyes.map(|eye| pose::seen_from(&moved, &eye));
                given.panel = pose::seen_from(&moved, &given.panel);
            }
        }
    }

    /// Finds the head, and gives it a View from the centre.
    fn look(&mut self, now: Time) -> Result<(), Ended> {
        let head = self.viewer.locate(&self.local, now).map_err(ended("xrLocateSpace"))?;
        let (flags, eyes) = self.session.locate_views(STEREO, now, &self.local).map_err(ended("xrLocateViews"))?;
        let known = head.location_flags.contains(SpaceLocationFlags::ORIENTATION_VALID | SpaceLocationFlags::POSITION_VALID) && flags.contains(ViewStateFlags::ORIENTATION_VALID | ViewStateFlags::POSITION_VALID);
        let tracked = known && head.location_flags.contains(self.tracked);
        let head = head.pose;
        self.tracking = tracked;
        if !known {
            return Ok(());
        }
        let eyes: [openxr::View; 2] = eyes.try_into().map_err(|e: Vec<_>| Ended::Failed(format!("the OpenXR runtime gives {} views for two eyes", e.len())))?;
        if tracked && self.visible() {
            self.located = true;
        }
        if !self.located {
            return Ok(());
        }
        self.looks = Way::looks(&head).unwrap_or(self.looks);
        let (panel, since) = self.panel;
        let panel = panel.after((now - since).as_nanos() as f32 / 1e9, self.looks);
        self.panel = (panel, now);
        let turn = panel.turn();
        let id = self.keeper.next_id();
        if self.given.len() == VIEWS {
            self.given.pop_front();
        }
        let panel = pose::in_front(&Posef { orientation: turn, position: Vector3f::default() }, HUD_DISTANCE);
        self.given.push_back(Given { id, time: now, eyes: eyes.map(|e| e.pose), panel });
        self.view = View { up: true, id, head, eyes: eyes.map(|e| Eye { from_head: pose::seen_from(&head, &e.pose), fov: e.fov }), panel: turn, ..self.view };
        Ok(())
    }

    fn tell(&mut self, now: Time, games: &[u32]) {
        self.views.retain(|pid, _| games.contains(pid));
        self.keeper.asked.retain(|pid, _| games.contains(pid) || picture::runs(*pid));
        let (resolution, full_size) = self.keeper.resolution();
        let turn_at = self.keeper.turn_at();
        let (raise, seated) = self.keeper.raise();
        if resolution != Resolution::Automatic {
            self.keeper.asked.values_mut().for_each(|a| a.automatic = None);
        }
        let up = self.looked.is_some_and(|at| at.elapsed() < self.keeper.patience.unseen);
        for &pid in games {
            let asked = self.keeper.asked.entry(pid).or_default();
            asked.full |= full_size.contains(&pid);
            asked.seated |= seated.contains(&pid);
            let raise = asked.raise(if asked.seated { 0.0 } else { f32::from(raise) * 10.0 }, now);
            let percent = match resolution {
                Resolution::Percent(percent) => percent,
                Resolution::Automatic if asked.full => {
                    asked.automatic = None;
                    size::FULL
                }
                Resolution::Automatic => asked.automatic.get_or_insert_default().percent(),
            };
            let size = size::part_of(self.view.size, percent);
            if asked.size != size {
                let first = asked.size == (0, 0);
                asked.size = size;
                if !first {
                    asked.changed = Some(now);
                }
                if !first || percent != size::FULL {
                    self.keeper.log(&format!("vr: process {pid} is asked for {}x{} for each eye, {percent}% of what the headset asks for", size.0, size.1));
                }
            }
            // The session's own View keeps the real head, which the picture is put in the headset by.
            let view = View { up, size, turn_at, ..self.view }.raised(raise);
            let block = self.views.entry(pid).or_insert_with(|| match ViewBlock::make(pid) {
                Ok(block) => Some(block),
                Err(e) => {
                    self.keeper.log(&format!("vr: process {pid} cannot be told where the head is: {e}"));
                    None
                }
            });
            if let Some(block) = block {
                block.show(&view);
            }
        }
    }

    /// Has the sizes that are left to HeadStart follow the pace. `inside` is the game that the player was shown in this frame, and
    /// `new` whether its picture is.
    fn fit(&mut self, step: Option<i64>, period: i64, inside: Option<u32>, new: bool) {
        let automatic = self.keeper.asked.values().any(|a| a.automatic.is_some());
        if !automatic {
            (self.rate, self.card) = ((None, None), None);
        } else if self.instance.exts().fb_display_refresh_rate.is_some() && self.rate.1.is_none_or(|at| at.elapsed() >= RATE_EVERY) {
            let rate = self.session.get_display_refresh_rate();
            if let Err(e) = &rate {
                self.keeper.once(format!("vr: the runtime does not say the headset's rate, which is taken from its frames: {e}"));
            }
            self.rate = (rate.ok(), Some(Instant::now()));
        }
        let goal = step.and_then(|_| self.goal.next(period, self.rate.0));
        let Keeper { asked, log, counters, .. } = &mut *self.keeper;
        for (pid, asked) in asked {
            let Some(automatic) = &mut asked.automatic else { continue };
            let world = self.shown.as_ref().is_some_and(|s| s.pid == *pid && s.world.is_some());
            let (Some(step), Some(goal), true) = (step, goal, world && inside == Some(*pid)) else {
                automatic.away();
                continue;
            };
            let unread = |why: String| log(&format!("vr: how busy the graphics card is cannot be read, so the size of the pictures stays as it is until it can: {why}"));
            let card = self.card.get_or_insert_with(|| Card::watch(self.luid, *counters).map_err(|e| unread(e.to_string())).ok());
            if let Some(why) = card.as_ref().and_then(Card::failed) {
                unread(why);
            }
            let card = card.as_mut().map_or((0, None), |c| c.of(*pid));
            if let Some(why) = automatic.next(size::Frame { step, goal, told: self.rate.0.is_some(), new, card }) {
                log(&format!("vr: process {pid} is asked for pictures of another size: {why}"));
            }
        }
    }

    /// The game to show and its picture: the one shown before any other, unless it stands still and
    /// another does not. Takes the picture down of a game that is gone or took it back.
    fn newest(&mut self, now: Time, games: &[u32]) -> Option<(u32, Shared)> {
        self.seen.retain(|pid, _| games.contains(pid));
        let shown = self.shown.as_ref().map(|s| s.pid);
        let mut unread = None;
        for &pid in games {
            match self.keeper.mapped.read_as(pid, share::parse) {
                Ok(Block::Torn) => {}
                Ok(Block::Empty) => {
                    self.seen.remove(&pid);
                }
                Ok(Block::Picture(shared)) => {
                    let seen = self.seen.entry(pid).or_insert_with(|| {
                        // It is not known to go on yet, and may not take the place of one that is shown.
                        let still = shown.is_some_and(|s| s != pid);
                        Seen { shared, moved: if still { Time::from_nanos(now.as_nanos() - STILL) } else { now } }
                    });
                    if seen.shared.both.frames != shared.both.frames {
                        seen.moved = now;
                    }
                    seen.shared = shared;
                }
                Err(e) => {
                    self.seen.remove(&pid);
                    unread = Some(e);
                }
            }
        }
        // The one in front is alone here.
        if let [pid] = games {
            if let Some(seen) = self.seen.get(pid).filter(|seen| (now - seen.moved).as_nanos() >= HANGS) {
                self.keeper.hung = Some((*pid, seen.shared.both.frames));
            }
        }
        if self.shown.as_ref().is_some_and(|s| !self.seen.contains_key(&s.pid)) {
            self.unshow();
        }
        let shown = self.shown.as_ref().map(|s| s.pid);
        let there = games.iter().filter_map(|pid| Some((*pid, self.seen.get(pid)?)));
        let newest = there.min_by_key(|(pid, seen)| (seen.still(now), Some(*pid) != shown)).map(|(pid, seen)| (pid, seen.shared));
        if newest.is_none() {
            self.unknown = None;
            self.refused = unread.map(State::unread);
        }
        newest
    }

    /// The game shown keeps up with the headset, and has no picture yet that can be taken for this frame.
    fn is_to_come(&mut self, now: Time, period: i64, newest: Option<(u32, Shared)>) -> Result<bool, Ended> {
        let (Some(shown), Some((pid, newest))) = (&self.shown, newest) else { return Ok(false) };
        if shown.pid != pid || now.as_nanos() - self.seen[&pid].moved.as_nanos() > KEEPS_UP * period {
            return Ok(false);
        }
        Ok(shown.frames == newest.both.frames || !self.gpu.copies_done().map_err(Ended::Lost)?)
    }

    fn unshow(&mut self) {
        self.shown = None;
        if !self.gpu.finish() {
            self.keeper.log("vr: the graphics card is not done with the game's pictures, and they are let go of all the same");
        }
        self.gpu.close();
        if let Some(upscaler) = &mut self.upscaler {
            upscaler.rest();
        }
    }

    /// Copies the newest picture of `pid` into the swapchains, where it is not there yet.
    fn take(&mut self, now: Time, pid: u32, newest: Shared) -> Result<(), Ended> {
        if self.shown.as_ref().is_some_and(|s| (s.pid, s.frames) == (pid, newest.both.frames)) || self.again.is_some_and(|at| now.as_nanos() < at.as_nanos()) {
            return Ok(());
        }
        // The game may draw over the picture before this one from the moment another is held.
        if !self.gpu.copies_done().map_err(Ended::Lost)? {
            return Ok(());
        }
        let resizing = self.keeper.asked.get(&pid).and_then(|a| a.changed).is_some_and(|at| (now - at).as_nanos() < RESIZING);
        if resizing && newest.world.is_none() && self.shown.as_ref().is_some_and(|s| s.pid == pid && s.world.is_some()) {
            return Ok(());
        }
        let Some(Some(view)) = self.views.get(&pid) else { return Ok(()) };
        let mapped = &mut self.keeper.mapped;
        let read = || match mapped.read_as(pid, share::parse) {
            Ok(Block::Picture(shared)) => Some(shared),
            // One that does not read now is said of at the next frame's look.
            _ => None,
        };
        let Some(picture) = held(newest, |handle| view.hold(handle), read) else { return Ok(()) };
        self.again = None;
        let world = match &picture.world {
            None => None,
            Some(world) => {
                let given = |id| self.given.iter().find(|g| g.id == id).copied();
                let Some(from) = given(world.id) else {
                    let since = *self.unknown.get_or_insert(now);
                    if (now - since).as_nanos() >= STILL && !self.seen[&pid].still(now) {
                        self.unshow();
                        self.refused = Some(State::Failed(format!("the game's pictures are drawn from views HeadStart does not know, or no longer: it remembers the last {VIEWS}")));
                    }
                    return Ok(());
                };
                if let Some(fov) = world.fov.iter().find(|f| !can_be(f)) {
                    self.refuse(now, format!("the game's picture has a field of view that cannot be: {fov:?}"));
                    return Ok(());
                }
                // A HUD may be of a View from long before the world's, as in a slow game that draws many pictures from one
                // frame, and that View goes when the runtime moves the centre without saying where to, or a session ends.
                let hud = world.hud.map(|hud| {
                    given(hud.id).unwrap_or_else(|| {
                        self.keeper.once("vr: the game's HUD was laid out from a view HeadStart does not know, or no longer, and is shown where the picture's own view has it".into());
                        from
                    })
                });
                Some(Placed { from, fov: world.fov, hud })
            }
        };
        let both = (picture.both.width, picture.both.height);
        if both.0 < 2 {
            // Half of it is nothing, and a runtime refuses a whole frame over that.
            self.refuse(now, format!("the game's picture is {}x{}, too narrow for two eyes", both.0, both.1));
            return Ok(());
        }
        let hud = picture.world.and_then(|w| w.hud);
        if self.taken != both {
            self.taken = both;
            self.gpu.close();
        }
        let opened = self.gpu.opened(picture.both.handle, both).and_then(|wide| Ok((wide, hud.map(|h| self.gpu.opened(h.handle, (h.width, h.height)).map(|t| (t, (h.width, h.height)))).transpose()?)));
        let (wide, hud) = match opened {
            Ok(opened) => opened,
            Err(why) => {
                self.gpu.there().map_err(Ended::Lost)?;
                self.refuse(now, why);
                return Ok(());
            }
        };
        let full = self.view.size;
        let eye = (both.0 / 2, both.1);
        // An engine may round its eyes to a few pixels less than all of the size.
        let small = world.is_some() && eye.0 + size::PIXELS <= full.0 && eye.1 + size::PIXELS <= full.1;
        let (mut wide, mut large) = (wide, both);
        match &mut self.upscaler {
            Some(upscaler) if small && upscaler.can(eye, full) => {
                let on = upscaler.on();
                match upscaler.draw(&self.gpu.device, &self.gpu.context, &wide, eye, full) {
                    Ok(made) => {
                        (wide, large) = (made, (full.0 * 2, full.1));
                        if !on {
                            self.keeper.log(&format!("vr: FSR 1 makes the game's pictures as large as the headset asks for, from {}x{} to {}x{} for each eye", eye.0, eye.1, full.0, full.1));
                        }
                    }
                    Err(why) => {
                        self.gpu.there().map_err(Ended::Lost)?;
                        self.keeper.log(&format!("vr: FSR 1 cannot make the game's pictures {}x{} for each eye, so they are shown at their own {}x{}: {why}", full.0, full.1, eye.0, eye.1));
                    }
                }
            }
            // A menu is flat, and the world is back after it.
            Some(upscaler) if world.is_some() => upscaler.rest(),
            _ => {}
        }
        let made = room_for(&self.session, &mut self.wide, large).and_then(|()| hud.as_ref().map_or(Ok(()), |(_, size)| room_for(&self.session, &mut self.hud, *size)));
        if let Err(e) = made {
            let why = ended("xrCreateSwapchain")(e);
            let Ended::Failed(why) = why else { return Err(why) };
            self.refuse(now, format!("{why}, for a picture of {}x{}", both.0, both.1));
            return Ok(());
        }
        let filling = ended("filling a swapchain");
        self.wide.as_mut().expect("made just above").fill(&self.gpu, &wide).map_err(&filling)?;
        if let Some((hud, _)) = &hud {
            self.hud.as_mut().expect("made just above").fill(&self.gpu, hud).map_err(&filling)?;
        }
        self.gpu.copies_given();
        // The eyes of the new size are here, and a flat picture after them is one the game means.
        if let Some(asked) = self.keeper.asked.get_mut(&pid).filter(|a| world.is_some() && both == (a.size.0 * 2, a.size.1)) {
            asked.changed = None;
        }
        self.shown = Some(Shown { pid, frames: picture.both.frames, follows: picture.follows, world });
        self.unknown = None;
        self.refused = None;
        Ok(())
    }

    /// Has what is to be said of a game with no picture ready for the headset, and answers which game that is.
    fn tell_player(&mut self) -> Result<Option<u32>, Ended> {
        let Some((pid, text)) = self.keeper.notice() else { return Ok(None) };
        if self.notice.as_ref().is_none_or(|(said, _)| *said != text) {
            let from = notice::texture(&self.gpu.device, &text).map_err(Ended::Failed)?;
            let mut chain = Chain::new(&self.session, notice::SIZE).map_err(ended("xrCreateSwapchain"))?;
            chain.fill(&self.gpu, &from).map_err(ended("filling a swapchain"))?;
            self.notice = Some((text, chain));
        }
        self.keeper.seen(pid);
        Ok(Some(pid))
    }

    /// The picture is left, and none is tried for a while.
    fn refuse(&mut self, now: Time, why: String) {
        self.refused = Some(State::Failed(why));
        self.again = Some(Time::from_nanos(now.as_nanos() + AGAIN));
        // The swapchain that the last one is in may have been let go of for this one.
        self.shown = None;
    }

    /// Hands the frame in, with what there is to see.
    fn end(&mut self, now: Time, wanted: bool, notice: bool) -> Result<(), Ended> {
        let shown = self.shown.as_ref().filter(|_| wanted && self.located).zip(self.wide.as_ref());
        let (views, projection, quads);
        let mut layers: Vec<&CompositionLayerBase<'_, D3D11>> = Vec::new();
        match shown {
            Some((Shown { world: Some(world), .. }, wide)) => {
                views = [0, 1].map(|e| CompositionLayerProjectionView::new().pose(world.from.eyes[e]).fov(world.fov[e]).sub_image(wide.eye(e as u32)));
                projection = CompositionLayerProjection::new().space(&self.local).views(&views);
                layers.push(&projection);
                if let Some((hud, by)) = self.hud.as_ref().zip(world.hud) {
                    quads = vec![CompositionLayerQuad::new()
                        .space(&self.local)
                        .layer_flags(CompositionLayerFlags::BLEND_TEXTURE_SOURCE_ALPHA)
                        .eye_visibility(EyeVisibility::BOTH)
                        .pose(by.panel)
                        .size(hud.metres(HUD_WIDTH, hud.size.0))
                        .sub_image(hud.part(0, hud.size.0))];
                    layers.push(&quads[0]);
                }
            }
            Some((Shown { world: None, .. }, wide)) => {
                let at = pose::in_front(&Posef::IDENTITY, DISTANCE);
                let quad = |eye, visible| CompositionLayerQuad::new().space(&self.local).eye_visibility(visible).pose(at).size(wide.metres(WIDTH, wide.size.0 / 2)).sub_image(wide.eye(eye));
                quads = vec![quad(0, EyeVisibility::LEFT), quad(1, EyeVisibility::RIGHT)];
                layers.extend(quads.iter().map(|q| &**q));
            }
            None => {
                if let Some((_, chain)) = self.notice.as_ref().filter(|_| notice) {
                    let at = pose::in_front(&Posef::IDENTITY, DISTANCE);
                    quads = vec![CompositionLayerQuad::new().space(&self.local).eye_visibility(EyeVisibility::BOTH).pose(at).size(chain.metres(WIDTH, chain.size.0)).sub_image(chain.part(0, chain.size.0))];
                    layers.push(&quads[0]);
                }
            }
        }
        self.stream.end(now, self.blend, &layers).map_err(ended("xrEndFrame"))
    }
}

/// Has the game keep its hands off its newest picture, and answers that. The game may show another
/// before it sees which one is held, and draw over that one, so what it shows is `read` again after
/// each `hold`. None while the game is too quick for that.
pub(super) fn held(mut newest: Shared, hold: impl Fn(u64), mut read: impl FnMut() -> Option<Shared>) -> Option<Shared> {
    for _ in 0..HOLD_TRIES {
        hold(newest.both.handle);
        let again = read()?;
        if again.both.handle == newest.both.handle {
            return Some(again);
        }
        newest = again;
    }
    None
}

/// Has `chain` be of `size`.
fn room_for(session: &openxr::Session<D3D11>, chain: &mut Option<Chain>, size: (u32, u32)) -> openxr::Result<()> {
    if chain.as_ref().is_none_or(|c| c.size != size) {
        // Two at once may be more than the graphics card has room for.
        *chain = None;
        *chain = Some(Chain::new(session, size)?);
    }
    Ok(())
}

fn can_be(f: &Fovf) -> bool {
    let within = |angle: f32| angle > -FRAC_PI_2 && angle < FRAC_PI_2;
    [f.angle_left, f.angle_right, f.angle_up, f.angle_down].into_iter().all(within) && f.angle_left < f.angle_right && f.angle_down < f.angle_up
}
