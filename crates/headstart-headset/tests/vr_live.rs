// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A room in a real headset, through this PC's own OpenXR runtime, with this process as the game:
//!
//! cargo test -p headstart-headset --test vr_live -- --ignored --nocapture
//!
//! Connect the headset to this PC first, and have it on within two minutes of starting this. The
//! terminal says what is being waited for. In the headset:
//!
//! 1. The room comes up, on a panel in it a bar that is empty. Look straight ahead.
//! 2. Three seconds after the runtime says that the headset is in use, the room jumps to where you
//!    look then, and the bar begins to fill. From here on it is thirty seconds, and the room should
//!    not move again.
//! 3. For the ten seconds in the middle the bar is orange, and only thirty pictures are drawn a
//!    second. Turning your head should look as steady as before; what is near may stutter as you
//!    lean.
//! 4. The room goes, and the terminal says "test result: ok".
//!
//! What is in the room:
//!
//! - The floor is 1.6 m below where your eyes were at the jump, in squares of one metre. The yellow
//!   line goes the way you faced.
//! - A cube of one metre stands on it. Its near side is two metres away. It should look that big and
//!   that far, and stay where it is as you turn, lean and walk round it.
//! - A red mark for the left eye and a blue one for the right, side by side over the cube. With one
//!   eye shut only the mark of the other is there.
//! - The panel, with a white rim, two metres ahead, as a game's HUD has it. What is behind it shows
//!   through.

#![cfg(windows)]

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

// The tests of the crate itself use the rest of both.
#[allow(dead_code)]
#[path = "../src/vr/game.rs"]
mod game;
#[allow(dead_code)]
#[path = "../src/vr/testing.rs"]
mod testing;

use game::{Drawn, Game};
use headstart_headset::vr::{installed, pose, share, State, Vr};
use openxr::{Entry, Fovf, Posef};
use windows::core::{s, Interface, PCSTR};
use windows::Win32::Foundation::{HMODULE, RECT};
use windows::Win32::Graphics::Direct3D::Fxc::D3DCompile;
use windows::Win32::Graphics::Direct3D::{ID3DBlob, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_DRIVER_TYPE, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Buffer, ID3D11Device, ID3D11DeviceContext, ID3D11DeviceContext1, ID3D11PixelShader, ID3D11Texture2D, ID3D11VertexShader, D3D11_BIND_CONSTANT_BUFFER, D3D11_BUFFER_DESC,
    D3D11_CPU_ACCESS_READ, D3D11_CREATE_DEVICE_FLAG, D3D11_MAPPED_SUBRESOURCE, D3D11_MAP_READ, D3D11_SDK_VERSION, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT, D3D11_USAGE_STAGING,
    D3D11_VIEWPORT,
};

/// How long the room stands from the jump on.
const LONG: Duration = Duration::from_secs(30);
/// From the headset being in use to the jump: it says so as soon as it is near the face.
const SETTLE: Duration = Duration::from_secs(3);
/// How long it is waited for.
const PUT_ON_WITHIN: Duration = Duration::from_secs(120);
const PANEL: (u32, u32) = (640, 240);

const SHADER: &str = r#"
cbuffer Eye : register(b0) {
    float4 at;       // The eye, in metres from the centre.
    float4 turned;   // Its orientation, x y z w.
    float4 tangents; // Of its field of view: left, right, up, down.
    float4 picture;  // Where its half begins, and how wide and high it is, in pixels.
    float4 mark;     // Where its mark is to the side, and its colour.
};

float4 vs(uint i : SV_VertexID) : SV_Position {
    return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1);
}

float3 turn(float4 q, float3 v) {
    return v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

float4 ps(float4 pixel : SV_Position) : SV_Target {
    float2 uv = float2(pixel.x - picture.x, pixel.y) / picture.yz;
    float3 way = turn(turned, float3(lerp(tangents.x, tangents.y, uv.x), lerp(tangents.z, tangents.w, uv.y), -1));
    float3 colour = lerp(float3(0.10, 0.12, 0.16), float3(0.02, 0.03, 0.08), saturate(normalize(way).y * 2));
    float nearest = 1e9;

    float down = (-1.6 - at.y) / way.y;
    float2 spot = at.xz + down * way.xz;
    float2 soft = max(fwidth(spot), 1e-4);
    if (down > 0) {
        nearest = down;
        float2 off = abs(frac(spot + 0.5) - 0.5);
        float2 lines = saturate((0.015 + soft - off) / soft);
        float3 painted = lerp(float3(0.07, 0.08, 0.09), float3(0.45, 0.50, 0.55), max(lines.x, lines.y));
        if (abs(spot.x) < 0.03 && spot.y < 0) painted = float3(0.8, 0.6, 0.05);
        colour = lerp(painted, float3(0.10, 0.12, 0.16), saturate(length(spot) / 25));
    }

    float3 low = (float3(-0.5, -1.6, -3.0) - at.xyz) / way;
    float3 high = (float3(0.5, -0.6, -2.0) - at.xyz) / way;
    float3 into = min(low, high), out_of = max(low, high);
    float enter = max(into.x, max(into.y, into.z));
    if (enter > 0 && enter < min(out_of.x, min(out_of.y, out_of.z)) && enter < nearest) {
        nearest = enter;
        float3 from_middle = at.xyz + enter * way - float3(0, -1.1, -2.5);
        float3 light = enter == into.y ? float3(0.75, 0.75, 0.70) : enter == into.x ? float3(0.25, 0.35, 0.45) : float3(0.40, 0.50, 0.60);
        float3 edge = abs(from_middle);
        float second = max(min(edge.x, edge.y), min(max(edge.x, edge.y), edge.z));
        colour = second > 0.48 ? float3(0.02, 0.02, 0.02) : light;
    }

    float ahead = (-2.0 - at.z) / way.z;
    float2 on = at.xy + ahead * way.xy - float2(mark.x, 0.45);
    if (ahead > 0 && ahead < nearest && max(abs(on.x), abs(on.y)) < 0.08) colour = mark.yzw;
    return float4(pow(saturate(colour), 1 / 2.2), 1);
}
"#;

struct Room {
    context: ID3D11DeviceContext1,
    device: ID3D11Device,
    vertex: ID3D11VertexShader,
    pixel: ID3D11PixelShader,
    eye: ID3D11Buffer,
}

fn compiled(entry: PCSTR, target: PCSTR) -> Vec<u8> {
    let (mut code, mut errors): (Option<ID3DBlob>, Option<ID3DBlob>) = (None, None);
    let bytes = |b: &ID3DBlob| unsafe { std::slice::from_raw_parts(b.GetBufferPointer().cast::<u8>(), b.GetBufferSize()) }.to_vec();
    if let Err(e) = unsafe { D3DCompile(SHADER.as_ptr().cast(), SHADER.len(), None, None, None, entry, target, 0, 0, &mut code, Some(&mut errors)) } {
        panic!("{e}: {}", errors.map_or(String::new(), |e| String::from_utf8_lossy(&bytes(&e)).into_owned()));
    }
    bytes(&code.unwrap())
}

impl Room {
    fn new(device: ID3D11Device) -> Room {
        let size = size_of::<[[f32; 4]; 5]>() as u32;
        let buffer = D3D11_BUFFER_DESC { ByteWidth: size, Usage: D3D11_USAGE_DEFAULT, BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32, CPUAccessFlags: 0, MiscFlags: 0, StructureByteStride: 0 };
        let (mut vertex, mut pixel, mut eye) = (None, None, None);
        let context: ID3D11DeviceContext = unsafe {
            device.CreateVertexShader(&compiled(s!("vs"), s!("vs_5_0")), None, Some(&mut vertex)).unwrap();
            device.CreatePixelShader(&compiled(s!("ps"), s!("ps_5_0")), None, Some(&mut pixel)).unwrap();
            device.CreateBuffer(&buffer, None, Some(&mut eye)).unwrap();
            device.GetImmediateContext().unwrap()
        };
        Room { context: context.cast().unwrap(), device, vertex: vertex.unwrap(), pixel: pixel.unwrap(), eye: eye.unwrap() }
    }

    /// Draws the room as eyes at `eyes` see it, the left eye's half first.
    fn draw(&self, into: &ID3D11Texture2D, size: (u32, u32), eyes: &[(Posef, Fovf); 2]) {
        let mut target = None;
        unsafe {
            self.device.CreateRenderTargetView(into, None, Some(&mut target)).unwrap();
            let context = &self.context;
            context.OMSetRenderTargets(Some(&[target]), None);
            context.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context.VSSetShader(&self.vertex, None);
            context.PSSetShader(&self.pixel, None);
            context.PSSetConstantBuffers(0, Some(&[Some(self.eye.clone())]));
            for (i, ((at, fov), mark)) in eyes.iter().zip([[-0.12, 0.9, 0.02, 0.02], [0.12, 0.05, 0.1, 0.9]]).enumerate() {
                let (width, height, q) = (size.0 as f32, size.1 as f32, at.orientation);
                let left = i as f32 * width;
                let tangents = [fov.angle_left, fov.angle_right, fov.angle_up, fov.angle_down].map(f32::tan);
                let eye = [[at.position.x, at.position.y, at.position.z, 0.0], [q.x, q.y, q.z, q.w], tangents, [left, width, height, 0.0], mark];
                context.UpdateSubresource(&self.eye, 0, None, eye.as_ptr().cast(), 0, 0);
                context.RSSetViewports(Some(&[D3D11_VIEWPORT { TopLeftX: left, TopLeftY: 0.0, Width: width, Height: height, MinDepth: 0.0, MaxDepth: 1.0 }]));
                context.Draw(3, 0);
            }
            context.OMSetRenderTargets(None, None);
        }
    }

    /// The panel, whose bar is as full as `share`. Its colours are premultiplied.
    fn panel(&self, into: &ID3D11Texture2D, share: f32, slow: bool) {
        let bar = if slow { [255, 150, 20, 255] } else { [60, 220, 90, 255] };
        let (width, height) = (PANEL.0 as i32, PANEL.1 as i32);
        let full = (share * (width - 80) as f32) as i32;
        let mut target = None;
        unsafe { self.device.CreateRenderTargetView(into, None, Some(&mut target)).unwrap() };
        let target = target.unwrap();
        // By the graphics card: pixel by pixel here is slower than a headset's frame.
        for (colour, left, top, right, bottom) in [([255; 4], 0, 0, width, height), ([20, 25, 35, 110], 6, 6, width - 6, height - 6), (bar, 40, 100, 40 + full, 140)] {
            if right > left {
                unsafe { self.context.ClearView(&target, &colour.map(|c: u8| c as f32 / 255.0), Some(&[RECT { left, top, right, bottom }])) };
            }
        }
    }
}

fn device(on: D3D_DRIVER_TYPE) -> ID3D11Device {
    let mut device = None;
    unsafe { D3D11CreateDevice(None, on, HMODULE::default(), D3D11_CREATE_DEVICE_FLAG(0), None, D3D11_SDK_VERSION, Some(&mut device), None, None) }.unwrap();
    device.unwrap()
}

/// Has the room stand in the headset that `runtime` finds, for `long` from `settle` after it is in
/// use.
fn stand(runtime: impl FnMut() -> openxr::Result<Entry> + Send + 'static, device: ID3D11Device, settle: Duration, long: Duration) {
    let pid = std::process::id();
    let in_use = Arc::new(AtomicBool::new(false));
    let log = {
        let in_use = in_use.clone();
        move |line: &str| {
            println!("{line}");
            if let Some(state) = line.strip_prefix("vr: the session is ") {
                in_use.store(state == "FOCUSED", Ordering::Release);
            }
        }
    };
    println!("looking for the headset: connect it to this PC and put it on within {} seconds", PUT_ON_WITHIN.as_secs());
    let mut vr = Vr::start(runtime, vec![pid], Box::new(log)).unwrap();
    let room = Room::new(device.clone());
    let mut game = Game::new(pid, device, (64, 64), PANEL);
    // HeadStart looks for a headset once a game has a picture.
    let first = game.free();
    game.show(first, None);

    let (mut size, mut id) = ((64, 64), 0);
    let (begun, mut used, mut jump) = (Instant::now(), None::<Instant>, None::<Instant>);
    // Those in the seconds in the middle on their own.
    let (mut last, mut drawn, mut inside) = (Instant::now(), [0u32; 2], false);
    loop {
        let share = jump.map_or(0.0, |at| at.elapsed().as_secs_f32() / long.as_secs_f32());
        if share >= 1.0 {
            break;
        }
        if jump.is_none() {
            assert!(begun.elapsed() < PUT_ON_WITHIN, "the runtime did not say that the headset is in use: {:?}", vr.state());
            match (in_use.load(Ordering::Acquire), used) {
                (false, _) => used = None,
                (true, None) => {
                    println!("the headset is in use: look straight ahead for {} seconds", settle.as_secs());
                    used = Some(Instant::now());
                }
                (true, Some(at)) if at.elapsed() >= settle => {
                    vr.recenter();
                    println!("the room now stands where you look, for {} seconds", long.as_secs());
                    jump = Some(Instant::now());
                }
                _ => {}
            }
        }
        let Some(view) = game.view().filter(|v| v.up && v.id > id) else {
            assert!(jump.is_none() || last.elapsed() < Duration::from_secs(20), "the headset is not seen any more: {:?}", vr.state());
            std::thread::sleep(Duration::from_micros(200));
            continue;
        };
        if id == 0 {
            println!("the headset asks for {}x{} for each eye, and sees {:?} and {:?}", view.size.0, view.size.1, view.eyes[0].fov, view.eyes[1].fov);
            println!("the eyes are {:.1} mm apart", (view.eyes[1].from_head.position.x - view.eyes[0].from_head.position.x) * 1000.0);
            println!("waiting for the runtime to say that the headset is in use");
        }
        id = view.id;
        if view.size != size {
            size = view.size;
            game.resize(size);
        }
        let slow = (1.0 / 3.0..2.0 / 3.0).contains(&share);
        let slot = game.free();
        let eyes = view.eyes.map(|e| (pose::within(&view.head, &e.from_head), e.fov));
        room.draw(&game.slot(slot).both, size, &eyes);
        room.panel(&game.slot(slot).hud, share, slow);
        game.show(slot, Some(Drawn { id, fov: view.eyes.map(|e| e.fov), hud: Some(id) }));
        if jump.is_some() {
            drawn[slow as usize] += 1;
            inside |= vr.state() == State::Inside(pid);
        }
        if slow {
            std::thread::sleep((last + Duration::from_nanos(1_000_000_000 / 30)).saturating_duration_since(Instant::now()));
        }
        last = Instant::now();
    }
    let third = long.as_secs_f32() / 3.0;
    println!("{:.0} pictures a second were drawn while the bar was green, and {:.0} while it was orange", drawn[0] as f32 / (2.0 * third), drawn[1] as f32 / third);
    let state = vr.state();
    vr.stop();
    let ended = vr.wait(Duration::from_secs(5));
    assert!(inside, "no picture reached the headset: {state:?}");
    assert!(ended, "the OpenXR runtime does not let go of the session");
}

#[test]
#[ignore = "needs an OpenXR headset that is on somebody's head"]
fn a_room_stands_around_the_player_for_thirty_seconds() {
    stand(installed, device(D3D_DRIVER_TYPE_HARDWARE), SETTLE, LONG);
}

/// The same with no headset, on the runtime of the crate's own tests.
#[test]
fn the_room_waits_for_the_headset_to_be_put_on_and_then_stands_where_the_player_looks() {
    use testing::{Layer, Runtime, Said};
    let at = |x: f32, y: f32| Posef { position: openxr::Vector3f { x, y, z: 0.0 }, ..Posef::IDENTITY };
    let (desk, put_on, settled) = (at(0.7, 0.7), at(0.1, 1.1), at(0.0, 1.2));
    let headset = Runtime::default();
    headset.script(|s| (s.by_itself, s.looks, s.size, s.head) = (false, false, (32, 24), desk));
    headset.run_free();
    use openxr::SessionState as S;
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED, S::VISIBLE] {
        headset.say(Said::State(state));
    }
    let panel_is_ahead_of = |head: Posef| {
        let want = pose::in_front(&head, 2.0).position;
        let until = Instant::now() + Duration::from_secs(20);
        loop {
            let seen = headset.last().and_then(|f| f.layers.into_iter().find_map(|l| if let Layer::Panel { pose, .. } = l { Some(pose.position) } else { None }));
            if seen.is_some_and(|p| [p.x - want.x, p.y - want.y, p.z - want.z].iter().all(|d| d.abs() < 1e-3)) {
                return;
            }
            assert!(Instant::now() < until, "the panel is at {seen:?}, not {want:?}");
            std::thread::sleep(Duration::from_millis(5));
        }
    };
    // Long enough for the last looks at the panel to come before the room closes on a busy machine.
    let (settle, long, entry) = (Duration::from_secs(2), Duration::from_secs(4), headset.entry());
    std::thread::scope(|scope| {
        let room = scope.spawn(move || stand(entry, device(D3D_DRIVER_TYPE_WARP), settle, long));
        panel_is_ahead_of(desk);
        std::thread::sleep(settle + long);
        assert!(!room.is_finished(), "it is not on yet");
        headset.head(put_on);
        let from = Instant::now();
        headset.say(Said::State(S::FOCUSED));
        panel_is_ahead_of(put_on);
        headset.head(settled);
        panel_is_ahead_of(settled);
        headset.head(put_on);
        std::thread::sleep(settle / 4);
        panel_is_ahead_of(settled);
        headset.script(|s| s.by_itself = true);
        room.join().unwrap();
        assert!(from.elapsed() >= settle + long);
    });
    headset.assert_left();
}

/// The colour at a place in `texture`.
fn colour(device: &ID3D11Device, texture: &ID3D11Texture2D) -> impl Fn(u32, u32) -> [u8; 4] {
    let (mut desc, mut copy, mut at) = (D3D11_TEXTURE2D_DESC::default(), None, D3D11_MAPPED_SUBRESOURCE::default());
    let pixels = unsafe {
        texture.GetDesc(&mut desc);
        let staging = D3D11_TEXTURE2D_DESC { Usage: D3D11_USAGE_STAGING, BindFlags: 0, MiscFlags: 0, CPUAccessFlags: D3D11_CPU_ACCESS_READ.0 as u32, ..desc };
        device.CreateTexture2D(&staging, None, Some(&mut copy)).unwrap();
        let (copy, context) = (copy.unwrap(), device.GetImmediateContext().unwrap());
        context.CopyResource(&copy, texture);
        context.Map(&copy, 0, D3D11_MAP_READ, 0, Some(&mut at)).unwrap();
        let pixels = std::slice::from_raw_parts(at.pData.cast::<u8>(), (at.RowPitch * desc.Height) as usize).to_vec();
        context.Unmap(&copy, 0);
        pixels
    };
    move |x, y| {
        let i = (y * at.RowPitch + x * 4) as usize;
        pixels[i..i + 4].try_into().unwrap()
    }
}

/// With no headset: what the player is asked to judge is itself right.
#[test]
fn the_room_is_as_big_and_as_far_as_it_is_said_to_be() {
    const EYE: u32 = 400;
    let device = device(D3D_DRIVER_TYPE_WARP);
    let room = Room::new(device.clone());
    let mut game = Game::new(u32::MAX - 3, device.clone(), (EYE, EYE), PANEL);
    let slot = game.free();
    // Half a right angle to each side, so a metre at two metres is a quarter of the eye's picture.
    let (quarter, half) = (std::f32::consts::FRAC_PI_4, EYE as f32 / 2.0);
    let fov = Fovf { angle_left: -quarter, angle_right: quarter, angle_up: quarter, angle_down: -quarter };
    let drawn = |at: Posef| {
        room.draw(&game.slot(slot).both, (EYE, EYE), &[(at, fov); 2]);
        let colour = colour(&device, &game.slot(slot).both);
        // At a place two metres ahead of the centre.
        move |eye: u32, x: f32, y: f32| colour(eye * EYE + (half + x / 2.0 * half) as u32, (half - y / 2.0 * half) as u32)
    };
    let seen = drawn(Posef::IDENTITY);
    let cube = seen(0, 0.0, -1.1);
    for (x, y) in [(-0.45, -1.1), (0.45, -1.1), (0.0, -0.65), (0.0, -1.55)] {
        assert_eq!((seen(0, x, y), seen(1, x, y)), (cube, cube), "{x} {y}");
    }
    for (x, y) in [(-0.55, -1.1), (0.55, -1.1), (0.0, -0.4), (0.0, -1.65)] {
        assert_ne!(seen(0, x, y), cube, "{x} {y}");
    }
    let (red, blue) = (seen(0, -0.12, 0.45), seen(1, 0.12, 0.45));
    assert!(red[0] > 200 && red[2] < 60 && blue[2] > 200 && blue[0] < 100, "{red:?} {blue:?}");
    assert!(seen(0, 0.12, 0.45)[2] < 200 && seen(1, -0.12, 0.45)[0] < 200, "each eye has its own mark only");

    // A step of half a metre to the right leaves all of it as far to the left.
    let mut at = Posef::IDENTITY;
    at.position.x = 0.5;
    let seen = drawn(at);
    assert_eq!((seen(0, -0.95, -1.1), seen(0, -0.05, -1.1)), (cube, cube));
    assert_ne!(seen(0, 0.05, -1.1), cube);
    // Turned a quarter to the left, the cube is out of sight.
    at.orientation = openxr::Quaternionf { x: 0.0, y: quarter.sin(), z: 0.0, w: quarter.cos() };
    let seen = drawn(at);
    assert!((-9..10).all(|x| seen(0, x as f32 / 5.0, -1.1) != cube));

    let hud = &game.slot(slot).hud;
    room.panel(hud, 0.5, true);
    let seen = colour(&device, hud);
    assert_eq!([seen(5, 5), seen(634, 200), seen(6, 6), seen(40, 100), seen(319, 139), seen(320, 120)], [[255; 4], [255; 4], [20, 25, 35, 110], [255, 150, 20, 255], [255, 150, 20, 255], [20, 25, 35, 110]]);
}
