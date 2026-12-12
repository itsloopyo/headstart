// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Shows a moving test pattern on HeadStart Camera, whose setup must have run, until Enter is
//! pressed or for the seconds given: `cargo run --example pattern -- 60 1280 720 30`.

#[cfg(windows)]
fn main() {
    use std::sync::Arc;
    use std::time::{Duration, Instant};

    use headstart_camera::tap::Tap;
    use headstart_camera::windows::{Server, VirtualCamera, FOR_THE_CAMERA_SERVICE};
    use headstart_camera::wire::Shape;
    use windows::Win32::Media::MediaFoundation::{MFStartup, MFSTARTUP_FULL, MF_VERSION};
    use windows::Win32::System::Com::{CoInitializeEx, COINIT_MULTITHREADED};

    let args: Vec<u32> = std::env::args().skip(1).map(|a| a.parse().expect("a whole number")).collect();
    let arg = |at: usize, or: u32| args.get(at).copied().unwrap_or(or);
    let seconds = arg(0, 0);
    let shape = Shape::new(arg(1, 1280), arg(2, 720), (arg(3, 30), 1)).unwrap();
    unsafe {
        CoInitializeEx(None, COINIT_MULTITHREADED).ok().unwrap();
        MFStartup(MF_VERSION, MFSTARTUP_FULL).unwrap();
    }
    let server = Server::new(shape, FOR_THE_CAMERA_SERVICE).unwrap();
    let tap = Arc::new(Tap::default());
    let stop = server.stop();
    let pipe = server.name.clone();
    let started = Instant::now();
    let serving = {
        let tap = tap.clone();
        std::thread::spawn(move || server.serve(&tap, |on| println!("{:7.3} s: {}", started.elapsed().as_secs_f64(), if on { "a viewer came" } else { "the viewer left" })).unwrap())
    };
    let camera = VirtualCamera::start(shape, &pipe).expect("starting the camera");
    println!("{:7.3} s: the camera is on", started.elapsed().as_secs_f64());
    let until = (seconds > 0).then(|| started + Duration::from_secs(seconds.into()));
    let enter = std::thread::spawn(move || {
        if until.is_none() {
            std::io::stdin().read_line(&mut String::new()).unwrap();
        }
    });
    let mut n = 0u32;
    while until.map_or(!enter.is_finished(), |t| Instant::now() < t) {
        tap.offer(|b| {
            draw(b, shape, n);
            Ok::<(), std::convert::Infallible>(())
        })
        .unwrap();
        n += 1;
        let next = started + Duration::from_secs_f64(f64::from(n) * f64::from(shape.fps.1) / f64::from(shape.fps.0));
        std::thread::sleep(next.saturating_duration_since(Instant::now()));
    }
    let leaving = Instant::now();
    camera.remove().expect("taking the camera off");
    println!("{:7.3} s: the camera is off, after {:?}; {} frames were dropped", started.elapsed().as_secs_f64(), leaving.elapsed(), tap.dropped());
    stop.set();
    serving.join().unwrap();

    /// Eight colour bars, a white square that crosses them in two seconds, and a frame counter
    /// as sixteen black or white blocks along the bottom, the lowest bit on the right.
    fn draw(b: &mut Vec<u8>, shape: Shape, n: u32) {
        const BARS: [(u8, u8, u8); 8] = [(235, 128, 128), (210, 16, 146), (170, 166, 16), (145, 54, 34), (106, 202, 222), (81, 90, 240), (41, 240, 110), (16, 128, 128)];
        let (w, h) = (shape.width as usize, shape.height as usize);
        b.resize(shape.frame_len(), 0);
        let (luma, colour) = b.split_at_mut(shape.luma_len());
        let per_crossing = 2 * shape.fps.0 as usize;
        let side = h / 6;
        let left = (n as usize % per_crossing) * (w - side) / per_crossing;
        for (y, row) in luma.chunks_exact_mut(w).enumerate() {
            for (x, p) in row.iter_mut().enumerate() {
                *p = if (h / 3..h / 3 + side).contains(&y) && (left..left + side).contains(&x) {
                    235
                } else if y >= h - h / 12 {
                    if n >> (15 - x * 16 / w) & 1 == 1 { 235 } else { 16 }
                } else {
                    BARS[x * 8 / w].0
                };
            }
        }
        for (y, row) in colour.chunks_exact_mut(w).enumerate() {
            for (x, p) in row.chunks_exact_mut(2).enumerate() {
                let (x, y) = (x * 2, y * 2);
                let plain = y >= h - h / 12 || ((h / 3..h / 3 + side).contains(&y) && (left..left + side).contains(&x));
                let (_, u, v) = if plain { (0, 128, 128) } else { BARS[x * 8 / w] };
                p.copy_from_slice(&[u, v]);
            }
        }
    }
}

#[cfg(not(windows))]
fn main() {}
