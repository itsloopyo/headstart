// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A room in a real headset, through this PC's own OpenXR runtime, with this process as the game.
//! Have the headset on and connected first. The room stands for thirty seconds:
//!
//! - The floor is 1.6 m below where your eyes were at the start, in squares of one metre. The
//!   yellow line goes the way you faced.
//! - A cube of one metre stands on it. Its near side is two metres away. It should look that big and
//!   that far, and stay where it is as you turn, lean and walk round it.
//! - A red mark for the left eye and a blue one for the right, side by side over the cube. With one
//!   eye shut only the mark of the other is there.
//! - A panel with a white rim two metres ahead, as a game's HUD has it. The bar in it fills up as
//!   the time runs, and what is behind the panel shows through.
//!
//! For ten seconds in the middle, while the bar is orange, only thirty pictures are drawn a second.
//! Turning your head should look as steady as before; what is near may stutter as you lean.
//!
//! cargo test -p headstart-headset --test vr_live -- --ignored --nocapture

#![cfg(windows)]

use std::time::{Duration, Instant};

// The tests of the crate itself use the rest of it.
#[allow(dead_code)]
#[path = "../src/vr/game.rs"]
mod game;

use game::{Drawn, Game};
use headstart_headset::vr::{installed, pose, share, State, Vr};
use openxr::{Fovf, Posef};
use windows::core::{s, PCSTR};
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Direct3D::Fxc::D3DCompile;
use windows::Win32::Graphics::Direct3D::{ID3DBlob, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_DRIVER_TYPE, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Buffer, ID3D11Device, ID3D11DeviceContext, ID3D11PixelShader, ID3D11Texture2D, ID3D11VertexShader, D3D11_BIND_CONSTANT_BUFFER, D3D11_BUFFER_DESC,
    D3D11_CPU_ACCESS_READ, D3D11_CREATE_DEVICE_FLAG, D3D11_MAPPED_SUBRESOURCE, D3D11_MAP_READ, D3D11_SDK_VERSION, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT, D3D11_USAGE_STAGING,
    D3D11_VIEWPORT,
};

const LONG: Duration = Duration::from_secs(30);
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
    context: ID3D11DeviceContext,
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
        let context = unsafe {
            device.CreateVertexShader(&compiled(s!("vs"), s!("vs_5_0")), None, Some(&mut vertex)).unwrap();
            device.CreatePixelShader(&compiled(s!("ps"), s!("ps_5_0")), None, Some(&mut pixel)).unwrap();
            device.CreateBuffer(&buffer, None, Some(&mut eye)).unwrap();
            device.GetImmediateContext().unwrap()
        };
        Room { context, device, vertex: vertex.unwrap(), pixel: pixel.unwrap(), eye: eye.unwrap() }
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
        let (width, height) = PANEL;
        let pixel = |x: u32, y: u32| {
            if x < 6 || y < 6 || x >= width - 6 || y >= height - 6 {
                [255; 4]
            } else if (100..140).contains(&y) && (40..40 + (share * (width - 80) as f32) as u32).contains(&x) {
                bar
            } else {
                [20, 25, 35, 110]
            }
        };
        let pixels: Vec<[u8; 4]> = (0..height).flat_map(|y| (0..width).map(move |x| pixel(x, y))).collect();
        unsafe { self.context.UpdateSubresource(into, 0, None, pixels.as_ptr().cast(), width * 4, 0) };
    }
}

fn device(on: D3D_DRIVER_TYPE) -> ID3D11Device {
    let mut device = None;
    unsafe { D3D11CreateDevice(None, on, HMODULE::default(), D3D11_CREATE_DEVICE_FLAG(0), None, D3D11_SDK_VERSION, Some(&mut device), None, None) }.unwrap();
    device.unwrap()
}

#[test]
#[ignore = "needs an OpenXR headset that is on somebody's head"]
fn a_room_stands_around_the_player_for_thirty_seconds() {
    let pid = std::process::id();
    let mut vr = Vr::start(installed, vec![pid], Box::new(|line| println!("{line}"))).unwrap();
    let device = device(D3D_DRIVER_TYPE_HARDWARE);
    let room = Room::new(device.clone());
    let mut game = Game::new(pid, device, (64, 64), PANEL);

    let mut size = (64, 64);
    let next_view = |game: &mut Game, after: u64, most: Duration, vr: &Vr| {
        let until = Instant::now() + most;
        loop {
            match game.view() {
                Some(view) if view.up && view.id > after => return view,
                _ => assert!(Instant::now() < until, "no view of the headset came for {most:?}: {:?}", vr.state()),
            }
            std::thread::sleep(Duration::from_micros(200));
        }
    };
    println!("looking for the headset for a minute: put it on");
    let mut view = next_view(&mut game, 0, Duration::from_secs(60), &vr);
    println!("the headset asks for {}x{} for each eye, and sees {:?} and {:?}", view.size.0, view.size.1, view.eyes[0].fov, view.eyes[1].fov);
    println!("the eyes are {:.1} mm apart", (view.eyes[1].from_head.position.x - view.eyes[0].from_head.position.x) * 1000.0);

    let (start, mut drawn, mut last, mut inside) = (Instant::now(), 0u32, Instant::now(), false);
    while start.elapsed() < LONG {
        let share = start.elapsed().as_secs_f32() / LONG.as_secs_f32();
        let slow = (1.0 / 3.0..2.0 / 3.0).contains(&share);
        if view.size != size {
            size = view.size;
            game.resize(size);
        }
        let slot = game.free();
        let eyes = view.eyes.map(|e| (pose::within(&view.head, &e.from_head), e.fov));
        room.draw(&game.slot(slot).both, size, &eyes);
        room.panel(&game.slot(slot).hud, share, slow);
        game.show(slot, Some(Drawn { id: view.id, fov: view.eyes.map(|e| e.fov), hud: true }));
        drawn += 1;
        inside |= vr.state() == State::Inside(pid);
        if slow {
            std::thread::sleep((last + Duration::from_nanos(1_000_000_000 / 30)).saturating_duration_since(Instant::now()));
        }
        last = Instant::now();
        view = next_view(&mut game, view.id, Duration::from_secs(20), &vr);
    }
    println!("{drawn} pictures were drawn");
    vr.stop();
    let ended = vr.wait(Duration::from_secs(5));
    assert!(inside, "no picture reached the headset: {:?}", vr.state());
    assert!(ended, "the OpenXR runtime does not let go of the session");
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
}
