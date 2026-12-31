// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! VR for a game that is running, with no headset and no OpenXR runtime: the head does what the
//! steps say, and what a headset would have been handed is written to a folder.
//!
//! cargo run -p headstart-headset --features test-support --example scripted_headset -- <pid> <folder> [size=2064x2208] [rate=90] [step ...]
//!
//! - `<name>:<yaw>,<pitch>,<roll>,<x>,<y>,<z>`: the head goes there, in degrees to the left, up and
//!   to the left, and in centimetres to the right, up and back. Once the game has drawn from there
//!   the frame is kept: `<name>-left.tga`, `<name>-right.tga` and `<name>-hud.tga`.
//! - `flip:<yaw>,<times>`: the head jumps between straight ahead and `<yaw>` with every other
//!   frame, and that many of the frames are kept as they come.
//! - `swing:<yaw>,<pitch>,<pictures>`, `swing:<yaw>,<pitch>,<roll>,<pictures>` or `swing:<yaw>,<pitch>,<roll>,<up>,<pictures>`: from straight ahead the head turns there in a third of a
//!   second, stays for a while and turns back, looking `<up>` degrees up all the while. `handed.json` has where the HUD's panel was in every
//!   frame, and how many pictures the game had shown by then. Every fourth frame is kept, that many
//!   each way, as `there<n>` and `back<n>`. Reading a frame's pixels holds the headset's clock up,
//!   so each comes from a swing of its own that ends with it.
//! - `run:<seconds>`: says how many of the headset's frames had a new picture, which are the ones HeadStart
//!   took and not the ones the game made. `trace.json` has of each picture the game made in that time how long
//!   after its view it was done, and how long after the game was last told where the head is. HeadStart looks
//!   for a picture at that moment and, where there is no new one, for a third of a frame after it. This keeps a
//!   processor core busy, and another run in the same folder writes over the file.
//! - `size:<percent>,<seconds>`: the game is asked for pictures of another size, by HeadStart itself for 0 percent, and `handed.json` has what the headset was
//!   shown in each of its frames from then on: how large, whether it was flat, and whether it was new.
//! - `raise:<centimetres>`: the player looks from that much higher a third of a second later, until VR is turned off.
//! - `wait:<seconds>`, and `off` and `on` for VR.
//!
//! `handed.json` says of each what it was drawn for. With no steps, it is [`STEPS`].

#[cfg(not(windows))]
fn main() {}

#[cfg(windows)]
fn main() {
    on_windows::main();
}

#[cfg(windows)]
mod on_windows {
    use std::ffi::{c_char, CStr};
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{fence, AtomicU32, Ordering};
    use std::sync::{Mutex, OnceLock};
    use std::time::{Duration, Instant};

    use headstart_headset::vr::testing::{Frame, Layer, Pixels, Runtime};
    use headstart_headset::vr::{Resolution, State, Vr};
    use openxr::sys::{self, pfn};
    use openxr::{Entry, Fovf, Posef, Quaternionf, Vector3f};
    use serde_json::{json, Value};
    use windows_sys::Win32::Foundation::HANDLE;
    use windows_sys::Win32::System::Memory::{MapViewOfFile, OpenFileMappingW, FILE_MAP_READ};

    const STEPS: &[&str] = &[
        "still:0,0,0,0,0,0", "left25:25,0,0,0,0,0", "right25:-25,0,0,0,0,0", "up20:0,20,0,0,0,0", "down20:0,-20,0,0,0,0", "leanleft:0,0,0,-15,0,0", "leanright:0,0,0,15,0,0",
        "roll15:0,0,15,0,0,0", "left60:60,0,0,0,0,0", "right60:-60,0,0,0,0,0", "again:0,0,0,0,0,0", "run:5",
    ];
    /// For `swing`: the frames that the head turns for, and how many go by for each one that is kept.
    const TURNS: usize = 30;
    const KEPT: usize = 4;
    /// The longest a game may take to draw from where the head is.
    const PATIENCE: Duration = Duration::from_secs(60);

    /// The runtime's own functions, behind the one that is answered here.
    struct Behind {
        find: pfn::GetInstanceProcAddr,
        wait: OnceLock<pfn::WaitFrame>,
    }
    static BEHIND: OnceLock<Behind> = OnceLock::new();

    /// The headset's clock, and what each of its frames found in the two blocks.
    struct Clock {
        period: Duration,
        next: Instant,
        blocks: Option<Blocks>,
        seen: Vec<Seen>,
    }
    static CLOCK: Mutex<Option<Clock>> = Mutex::new(None);

    #[derive(Clone, Copy)]
    struct Seen {
        at: Instant,
        /// The newest view the game was given, and the one its newest picture was drawn from.
        view: u64,
        drawn: u64,
        frames: u64,
        /// The newest picture, and the one HeadStart took last.
        newest: u64,
        taken: u64,
    }

    struct Blocks {
        view: *const u8,
        picture: *const u8,
    }
    // SAFETY: views of shared memory, which are the process's and stay for as long as it runs.
    unsafe impl Send for Blocks {}

    impl Blocks {
        fn open(pid: u32) -> Option<Blocks> {
            let open = |what: &str| {
                let name: Vec<u16> = format!("Local\\HeadStart.{what}.{pid}\0").encode_utf16().collect();
                // SAFETY: a NUL-terminated name, and a mapping that was just opened.
                unsafe {
                    let mapping: HANDLE = OpenFileMappingW(FILE_MAP_READ, 0, name.as_ptr());
                    if mapping.is_null() {
                        return None;
                    }
                    let at = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0).Value.cast::<u8>().cast_const();
                    (!at.is_null()).then_some(at)
                }
            };
            Some(Blocks { view: open("View")?, picture: open("Stereo")? })
        }

        fn number(block: *const u8, at: usize) -> u64 {
            // SAFETY: within the block's page, at a multiple of eight.
            unsafe { block.add(at).cast::<u64>().read_volatile() }
        }

        fn seen(&self) -> Seen {
            let sequence = || {
                // SAFETY: in the picture's block, which the game writes.
                let at = unsafe { AtomicU32::from_ptr(self.picture.add(8).cast_mut().cast()) };
                at.load(Ordering::Acquire)
            };
            loop {
                let before = sequence();
                let seen = self.copied();
                fence(Ordering::Acquire);
                if before % 2 == 0 && sequence() == before {
                    return seen;
                }
            }
        }

        fn copied(&self) -> Seen {
            Seen { at: Instant::now(), view: Self::number(self.view, 16), drawn: Self::number(self.picture, 48), frames: Self::number(self.picture, 32), newest: Self::number(self.picture, 24), taken: Self::number(self.view, 168) }
        }
    }

    unsafe extern "system" fn wait_frame(session: sys::Session, info: *const sys::FrameWaitInfo, out: *mut sys::FrameState) -> sys::Result {
        let next = {
            let mut clock = CLOCK.lock().unwrap();
            let clock = clock.as_mut().expect("set before VR starts");
            if let Some(blocks) = &clock.blocks {
                clock.seen.push(blocks.seen());
            }
            let now = Instant::now();
            clock.next = if clock.next + clock.period > now { clock.next + clock.period } else { now };
            clock.next
        };
        std::thread::sleep(next.saturating_duration_since(Instant::now()));
        // SAFETY: the caller's own arguments.
        unsafe { BEHIND.get().and_then(|b| b.wait.get()).expect("asked for first")(session, info, out) }
    }

    unsafe extern "system" fn find(instance: sys::Instance, name: *const c_char, out: *mut Option<pfn::VoidFunction>) -> sys::Result {
        let behind = BEHIND.get().expect("set before the runtime is given out");
        // SAFETY: the caller's own arguments, and each function as what its name says it is.
        unsafe {
            let answer = (behind.find)(instance, name, out);
            if CStr::from_ptr(name).to_bytes() == b"xrWaitFrame" {
                behind.wait.get_or_init(|| std::mem::transmute::<pfn::VoidFunction, pfn::WaitFrame>((*out).unwrap()));
                *out = Some(std::mem::transmute::<pfn::WaitFrame, pfn::VoidFunction>(wait_frame));
            }
            answer
        }
    }

    struct Worn {
        vr: Vr,
        runtime: Runtime,
    }

    fn put_on(pid: u32, size: (u32, u32), rate: f64) -> Worn {
        let runtime = Runtime::default();
        runtime.on_first_card();
        runtime.script(|s| (s.size, s.period, s.looks) = (size, (1e9 / rate) as i64, false));
        *CLOCK.lock().unwrap() = Some(Clock { period: Duration::from_secs_f64(1.0 / rate), next: Instant::now(), blocks: None, seen: Vec::new() });
        let mut entry = runtime.entry();
        let paced = move || {
            let own = entry()?;
            BEHIND.get_or_init(|| Behind { find: own.fp().get_instance_proc_addr, wait: OnceLock::new() });
            // SAFETY: the test runtime's functions, one of them behind another that does the same.
            unsafe { Entry::from_get_instance_proc_addr(find, &()) }
        };
        let started = Instant::now();
        let vr = Vr::start(paced, vec![pid], Box::new(|line| println!("  {line}"))).unwrap();
        runtime.run_free();
        while !matches!(vr.state(), State::Inside(_) | State::Flat(_)) {
            assert!(started.elapsed() < Duration::from_secs(60), "no picture came: {:?}", vr.state());
            std::thread::sleep(Duration::from_millis(5));
        }
        println!("{:?} after {:.0} ms", vr.state(), started.elapsed().as_secs_f64() * 1000.0);
        CLOCK.lock().unwrap().as_mut().unwrap().blocks = Blocks::open(pid);
        Worn { vr, runtime }
    }

    impl Worn {
        fn take_off(mut self) {
            CLOCK.lock().unwrap().as_mut().unwrap().blocks = None;
            self.vr.stop();
            self.runtime.run_free();
            assert!(self.vr.wait(Duration::from_secs(10)), "the session does not end");
            self.runtime.assert_left();
        }

        /// Waits until the game shows what it drew from where the head is now.
        fn settle(&self) {
            let seen = || CLOCK.lock().unwrap().as_ref().and_then(|c| c.blocks.as_ref().map(Blocks::seen)).expect("the game shows pictures");
            let from = Instant::now();
            let wait = |done: &mut dyn FnMut() -> bool| {
                while !done() {
                    assert!(from.elapsed() < PATIENCE, "the game does not draw from where the head is");
                    std::thread::sleep(Duration::from_millis(2));
                }
            };
            // The frame that is under way still has the old head.
            let told = seen().view + 2;
            wait(&mut || seen().view >= told);
            // A flat picture says no view it was drawn from.
            let frames = seen().frames;
            wait(&mut || seen().drawn >= told || (seen().drawn == 0 && seen().frames > frames + 3));
            // And the headset has taken it.
            let taken = seen().view + 3;
            wait(&mut || seen().view >= taken);
        }

        /// The next frame, with its pixels.
        fn look(&self) -> Frame {
            self.runtime.script(|s| s.looks = true);
            self.runtime.go();
            let first = self.runtime.handed_in();
            // One was on its way without its pixels.
            let whole = |f: &Frame| f.layers.iter().all(|l| match l {
                Layer::World { eyes, .. } => eyes.iter().all(|e| !e.2.rgba.is_empty()),
                Layer::Panel { pixels, .. } => !pixels.rgba.is_empty(),
            });
            let frame = if whole(&first) { first } else { self.runtime.frame() };
            self.runtime.script(|s| s.looks = false);
            assert!(whole(&frame));
            frame
        }
    }

    fn turned(yaw: f32, pitch: f32, roll: f32) -> Quaternionf {
        let [y, x, z] = [yaw, pitch, roll].map(|a| (a.to_radians() / 2.0).sin_cos());
        // Y, then X, then Z.
        Quaternionf {
            w: y.1 * x.1 * z.1 + y.0 * x.0 * z.0,
            x: y.1 * x.0 * z.1 + y.0 * x.1 * z.0,
            y: y.0 * x.1 * z.1 - y.1 * x.0 * z.0,
            z: y.1 * x.1 * z.0 - y.0 * x.0 * z.1,
        }
    }

    fn head(numbers: &[f32]) -> Posef {
        let [yaw, pitch, roll, x, y, z] = numbers else { panic!("a head is yaw,pitch,roll,x,y,z: {numbers:?}") };
        Posef { orientation: turned(*yaw, *pitch, *roll), position: Vector3f { x: x / 100.0, y: y / 100.0, z: z / 100.0 } }
    }

    fn write(path: &Path, pixels: &Pixels) {
        let mut file = vec![0u8; 18];
        file[2] = 2;
        file[12..14].copy_from_slice(&(pixels.width as u16).to_le_bytes());
        file[14..16].copy_from_slice(&(pixels.height as u16).to_le_bytes());
        (file[16], file[17]) = (32, 0x28);
        file.extend(pixels.rgba.iter().flat_map(|[r, g, b, a]| [*b, *g, *r, *a]));
        std::fs::write(path, file).unwrap();
    }

    fn pose(p: &Posef) -> Value {
        let (at, q) = (p.position, p.orientation);
        json!({ "at": [at.x, at.y, at.z], "turn": [q.x, q.y, q.z, q.w] })
    }

    /// Where the HUD's panel is in a frame.
    fn panel(frame: &Frame) -> Option<Value> {
        frame.layers.iter().find_map(|l| if let Layer::Panel { pose: at, .. } = l { Some(pose(at)) } else { None })
    }

    fn fov(f: &Fovf) -> Value {
        json!([f.angle_left, f.angle_right, f.angle_up, f.angle_down])
    }

    /// Whether the eyes of a frame are where a head that is `there` has them. A flat picture has none.
    fn drawn_from(frame: &Frame, there: &Posef) -> bool {
        frame.layers.iter().all(|layer| {
            let Layer::World { eyes, .. } = layer else { return true };
            let sum = |of: fn(&Posef) -> [f32; 4]| eyes.iter().map(|(at, ..)| of(at)).reduce(|a, b| std::array::from_fn(|i| a[i] + b[i])).expect("two eyes");
            let turn = sum(|p| [p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w]);
            let at = sum(|p| [p.position.x, p.position.y, p.position.z, 0.0]);
            let (q, p) = (there.orientation, there.position);
            let along = turn[0] * q.x + turn[1] * q.y + turn[2] * q.z + turn[3] * q.w;
            let off = [at[0] / 2.0 - p.x, at[1] / 2.0 - p.y, at[2] / 2.0 - p.z];
            // Within a degree, and 3 cm, as the eyes sit a little ahead of the middle of the head.
            along.abs() / turn.iter().map(|v| v * v).sum::<f32>().sqrt() > 0.99996 && off.iter().map(|v| v * v).sum::<f32>() < 0.03 * 0.03
        })
    }

    fn keep(folder: &Path, name: &str, frame: &Frame) -> Value {
        let ids = CLOCK.lock().unwrap().as_ref().and_then(|c| c.blocks.as_ref().map(Blocks::seen));
        let mut said = json!({ "name": name, "newest_picture_id": ids.map(|i| i.drawn), "newest_view_id": ids.map(|i| i.view) });
        for layer in &frame.layers {
            match layer {
                Layer::World { eyes, .. } => {
                    for ((at, sees, pixels), eye) in eyes.iter().zip(["left", "right"]) {
                        write(&folder.join(format!("{name}-{eye}.tga")), pixels);
                        said[eye] = json!({ "pose": pose(at), "fov": fov(sees), "size": [pixels.width, pixels.height] });
                    }
                }
                Layer::Panel { pose: at, metres, pixels, .. } => {
                    write(&folder.join(format!("{name}-hud.tga")), pixels);
                    said["hud"] = json!({ "pose": pose(at), "metres": [metres.0, metres.1], "size": [pixels.width, pixels.height] });
                }
            }
        }
        println!("{name}: {} layers", frame.layers.len());
        said
    }

    /// Each picture the game says it has within `seconds`: as it was found, and when, against the views it was given.
    fn trace(pid: u32, seconds: f64) -> (Vec<Seen>, Vec<Value>) {
        let blocks = Blocks::open(pid).expect("the game has both blocks");
        let (from, ms) = (Instant::now(), |d: Duration| d.as_secs_f64() * 1000.0);
        let (mut told, mut found, mut pictures) = (std::collections::BTreeMap::new(), Vec::new(), Vec::new());
        let mut last = blocks.seen();
        while from.elapsed().as_secs_f64() < seconds {
            let now = blocks.seen();
            if now.view != last.view {
                told.insert(now.view, now.at);
            }
            if now.frames != last.frames {
                found.push(now);
                let since = |view: u64| told.get(&view).map(|at| ms(now.at - *at));
                pictures.push(json!({ "at_ms": ms(now.at - from), "picture": now.frames, "after_its_view_ms": since(now.drawn), "after_the_last_view_ms": since(now.view) }));
            }
            last = now;
            std::thread::yield_now();
        }
        (found, pictures)
    }

    fn run(pid: u32, folder: &Path, seconds: f64) -> Value {
        CLOCK.lock().unwrap().as_mut().unwrap().seen.clear();
        let (found, pictures) = trace(pid, seconds);
        let seen = std::mem::take(&mut CLOCK.lock().unwrap().as_mut().unwrap().seen);
        let (first, last) = (seen.first().expect("the headset has frames"), seen.last().unwrap());
        let long = (last.at - first.at).as_secs_f64();
        let mut new: Vec<Instant> = Vec::new();
        for (before, now) in seen.iter().zip(&seen[1..]) {
            // The game never draws over the one that is held, so another has another handle.
            if now.taken != before.taken {
                new.push(now.at);
            }
        }
        let longest = new.windows(2).map(|w| (w[1] - w[0]).as_secs_f64() * 1000.0).fold(0.0, f64::max);
        let mut behind: Vec<u64> = seen
            .iter()
            .filter_map(|s| {
                let taken = found.iter().rev().find(|f| f.at <= s.at && f.newest == s.taken && f.drawn != 0)?;
                Some(s.view.saturating_sub(taken.drawn))
            })
            .collect();
        behind.sort_unstable();
        let at = |share: f64| behind.get((share * behind.len() as f64) as usize).copied();
        let mut takes: Vec<f64> = pictures.iter().filter_map(|p| p["after_its_view_ms"].as_f64()).collect();
        takes.sort_unstable_by(f64::total_cmp);
        let taking = |share: f64| takes.get((share * takes.len() as f64) as usize).copied();
        std::fs::write(folder.join("trace.json"), serde_json::to_string_pretty(&pictures).unwrap()).unwrap();
        let said = json!({
            "seconds": long,
            "a_picture_takes_ms_5_50_95": [taking(0.05), taking(0.5), taking(0.95)],
            "headset_frames_per_second": (seen.len() - 1) as f64 / long,
            "game_pictures_per_second": (last.frames - first.frames) as f64 / long,
            "headset_frames_with_a_new_picture": new.len(),
            "longest_without_a_new_one_ms": longest,
            "views_behind_median": at(0.5),
            "views_behind_95": at(0.95),
        });
        println!("{said:#}");
        said
    }

    pub fn main() {
        let mut args = std::env::args().skip(1);
        let pid: u32 = args.next().and_then(|a| a.parse().ok()).expect("the game's process id");
        let folder = PathBuf::from(args.next().expect("a folder for the pictures"));
        std::fs::create_dir_all(&folder).unwrap();
        let (mut size, mut rate, mut steps) = ((2064, 2208), 90.0, Vec::new());
        for a in args {
            if let Some(s) = a.strip_prefix("size=") {
                let (w, h) = s.split_once('x').expect("size=<width>x<height>");
                size = (w.parse().unwrap(), h.parse().unwrap());
            } else if let Some(r) = a.strip_prefix("rate=") {
                rate = r.parse().unwrap();
            } else {
                steps.push(a);
            }
        }
        if steps.is_empty() {
            steps = STEPS.iter().map(|s| s.to_string()).collect();
        }

        let mut worn = Some(put_on(pid, size, rate));
        let mut handed = Vec::new();
        for step in &steps {
            let (name, rest) = step.split_once(':').unwrap_or((step, ""));
            let numbers: Vec<f32> = rest.split(',').filter(|n| !n.is_empty()).map(|n| n.parse().expect("a number")).collect();
            match name {
                "off" => worn.take().expect("VR is on").take_off(),
                "on" => worn = Some(put_on(pid, size, rate)),
                "raise" => worn.as_ref().expect("VR is on").vr.raise(numbers[0] as u8, Vec::new()),
                "wait" => std::thread::sleep(Duration::from_secs_f32(numbers[0])),
                "run" => handed.push(json!({ "name": "run", "run": run(pid, &folder, numbers[0].into()) })),
                "size" => {
                    let worn = worn.as_ref().expect("VR is on");
                    let seen = || CLOCK.lock().unwrap().as_ref().and_then(|c| c.blocks.as_ref().map(Blocks::seen)).expect("the game shows pictures");
                    worn.runtime.go();
                    worn.runtime.handed_in();
                    worn.vr.draw_at(if numbers[0] == 0.0 { Resolution::Automatic } else { Resolution::Percent(numbers[0] as u32) }, Vec::new());
                    let (from, mut taken, mut last) = (Instant::now(), seen().taken, Duration::ZERO);
                    let (mut frames, mut longest, mut flat) = (Vec::new(), Duration::ZERO, 0);
                    while from.elapsed().as_secs_f32() < numbers[1] {
                        let frame = worn.runtime.frame();
                        let (at, now) = (from.elapsed(), seen());
                        let new = now.taken != taken;
                        taken = now.taken;
                        if new {
                            longest = longest.max(at - last);
                            last = at;
                        }
                        let size = match frame.layers.first() {
                            Some(Layer::World { eyes, .. }) => Some((eyes[0].2.width, eyes[0].2.height)),
                            _ => None,
                        };
                        flat += u32::from(size.is_none());
                        frames.push(json!({ "ms": at.as_secs_f64() * 1000.0, "size": size, "new": new, "handed_over_flat": now.drawn == 0 }));
                    }
                    worn.runtime.run_free();
                    println!("size {}: longest without a new picture {:.0} ms, {flat} of {} frames flat", numbers[0], longest.as_secs_f64() * 1000.0, frames.len());
                    handed.push(json!({ "name": step, "size": frames }));
                }
                "flip" => {
                    let worn = worn.as_ref().expect("VR is on");
                    let mut kept = Vec::new();
                    worn.runtime.go();
                    worn.runtime.handed_in();
                    // An odd number of frames to each picture that is kept, so that both heads are.
                    let mut yaws = [0.0, numbers[0]].into_iter().cycle();
                    for _ in 0..numbers[1] as u32 {
                        for yaw in yaws.by_ref().take(3) {
                            worn.runtime.head(head(&[yaw, 0.0, 0.0, 0.0, 0.0, 0.0]));
                            worn.runtime.frame();
                        }
                        kept.push(worn.look());
                    }
                    worn.runtime.run_free();
                    handed.extend(kept.iter().enumerate().map(|(i, frame)| keep(&folder, &format!("flip{i}"), frame)));
                }
                "swing" => {
                    let worn = worn.as_ref().expect("VR is on");
                    let (yaw, pitch, roll, up, pictures) = match numbers[..] {
                        [yaw, pitch, pictures] => (yaw, pitch, 0.0, 0.0, pictures),
                        [yaw, pitch, roll, pictures] => (yaw, pitch, roll, 0.0, pictures),
                        [yaw, pitch, roll, up, pictures] => (yaw, pitch, roll, up, pictures),
                        _ => panic!("a swing is yaw,pitch,pictures, yaw,pitch,roll,pictures or yaw,pitch,roll,up,pictures: {numbers:?}"),
                    };
                    let way = KEPT * pictures as usize;
                    assert!(way >= TURNS, "a swing keeps {} pictures or more each way, or the head has not turned by the last", TURNS.div_ceil(KEPT));
                    worn.runtime.head(head(&[0.0, up, 0.0, 0.0, 0.0, 0.0]));
                    worn.runtime.go();
                    let home = panel(&worn.runtime.handed_in());
                    // The frames up to the last, and then the way home.
                    let swing = |last: usize, keeps: bool| {
                        let from = Instant::now();
                        let mut frames = Vec::new();
                        for i in 0..=last {
                            let gone = ((i % way + 1) as f32 / TURNS as f32).min(1.0);
                            let share = if i < way { gone } else { 1.0 - gone };
                            worn.runtime.head(head(&[yaw * share, up + pitch * share, roll * share, 0.0, 0.0, 0.0]));
                            worn.runtime.script(|s| s.looks = keeps && i == last);
                            let frame = worn.runtime.frame();
                            let pictures = CLOCK.lock().unwrap().as_ref().and_then(|c| c.blocks.as_ref().map(|b| b.seen().frames));
                            let said = json!({ "way": if i < way { "there" } else { "back" }, "ms": from.elapsed().as_secs_f64() * 1000.0, "head": [yaw * share, up + pitch * share, roll * share], "hud": panel(&frame), "pictures": pictures });
                            frames.push((frame, said));
                        }
                        worn.runtime.script(|s| s.looks = false);
                        worn.runtime.head(head(&[0.0, up, 0.0, 0.0, 0.0, 0.0]));
                        let from = Instant::now();
                        while panel(&worn.runtime.frame()) != home {
                            assert!(from.elapsed() < PATIENCE, "the HUD's panel does not come home");
                        }
                        frames
                    };
                    let whole: Vec<Value> = swing(2 * way - 1, false).into_iter().map(|(_, said)| said).collect();
                    let mut kept = Vec::new();
                    for i in (KEPT - 1..2 * way).step_by(KEPT) {
                        let name = format!("{}{}", if i < way { "there" } else { "back" }, i % way / KEPT);
                        let mut frames = swing(i, true);
                        let ((frame, last), (_, first)) = (frames.pop().expect("the frame that is kept"), frames.swap_remove(0));
                        kept.push((name, frame, first, last));
                    }
                    worn.runtime.run_free();
                    for (name, frame, first, last) in &kept {
                        let mut said = keep(&folder, name, frame);
                        (said["from"], said["till"]) = (first.clone(), last.clone());
                        handed.push(said);
                    }
                    handed.push(json!({ "name": "swing", "swing": whole }));
                }
                _ => {
                    let worn = worn.as_ref().expect("VR is on");
                    let there = head(&numbers);
                    worn.runtime.head(there);
                    let from = Instant::now();
                    let frame = loop {
                        worn.settle();
                        let frame = worn.look();
                        // Before the files are written, as the game takes a clock that stands still for an app that has gone.
                        worn.runtime.run_free();
                        // On a busy machine a picture is with the headset later than the game says it is drawn.
                        if drawn_from(&frame, &there) {
                            break frame;
                        }
                        assert!(from.elapsed() < PATIENCE, "the headset does not show what the game draws from where the head is");
                    };
                    handed.push(keep(&folder, name, &frame));
                }
            }
        }
        if let Some(worn) = worn {
            worn.take_off();
        }
        std::fs::write(folder.join("handed.json"), serde_json::to_string_pretty(&handed).unwrap()).unwrap();
    }
}
