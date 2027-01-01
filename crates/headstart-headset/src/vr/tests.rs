// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! VR from end to end, but for the headset: a runtime of our own that keeps every frame
//! ([`super::testing`]), and a game with real shared textures in a real process's name
//! ([`super::game`]).

use openxr::sys::Result as Xr;
use openxr::{CompositionLayerFlags, EyeVisibility, Fovf, Posef, Quaternionf, SessionState as S};
use windows::Win32::Graphics::Direct3D11::ID3D11Device;
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;

use super::game::{shared, software_card, Drawn, Game, Process};
use super::pose::tests::{about, at, same};
use super::share::{PICTURE_VERSION, VIEW_VERSION};
use super::testing::{eyes, Frame, Layer, Pixels, Runtime, Said, Tracking, FOV, HEADSET, NAME};
use super::*;

const EYE: (u32, u32) = (6, 4);
const PANEL: (u32, u32) = (8, 3);
const RED: [u8; 4] = [200, 10, 20, 255];
const BLUE: [u8; 4] = [10, 20, 200, 255];
const GREEN: [u8; 4] = [0, 90, 0, 128];
const UP: [f32; 3] = [0.0, 1.0, 0.0];
/// The field of view the game draws at, which is not the headset's.
const DRAWN_AT: [Fovf; 2] = [Fovf { angle_left: -1.0, angle_right: 0.9, angle_up: 0.85, angle_down: -0.9 }, Fovf { angle_left: -0.9, angle_right: 1.0, angle_up: 0.85, angle_down: -0.9 }];
const SECOND: i64 = 1_000_000_000;
/// Longer than any test takes.
const NEVER: Duration = Duration::from_secs(3600);
/// Nothing is over in it because the PC that runs the tests is slow.
const PATIENT: Patience = Patience { deserted: NEVER, answers: NEVER, ..PATIENCE };

fn no_counters() -> Result<Box<dyn card::Counters>, String> {
    Err("no such counter".into())
}

struct Rig {
    vr: Vr,
    headset: Runtime,
    game: Game,
    process: Process,
    lines: Arc<Mutex<Vec<String>>>,
}

fn start(headset: &Runtime, games: Vec<u32>, patience: Patience) -> (Vr, Arc<Mutex<Vec<String>>>) {
    let lines = Arc::new(Mutex::new(Vec::new()));
    let log = {
        let lines = lines.clone();
        Box::new(move |line: &str| lines.lock().unwrap().push(line.to_string()))
    };
    (Vr::with(patience, no_counters, headset.entry(), games, log).unwrap(), lines)
}

impl Rig {
    fn new() -> Rig {
        Rig::with(|_| {})
    }

    fn with(script: impl FnOnce(&mut testing::Script)) -> Rig {
        Rig::patient(PATIENT, script)
    }

    /// The game has had a picture, so that the headset is looked for, and has none now.
    fn patient(patience: Patience, script: impl FnOnce(&mut testing::Script)) -> Rig {
        let mut rig = Rig::unpictured(patience, script);
        rig.draw_flat();
        until("the headset is looked for", || rig.said("looking for the headset") == 1);
        rig.game.show_none();
        rig
    }

    fn unpictured(patience: Patience, script: impl FnOnce(&mut testing::Script)) -> Rig {
        let headset = Runtime::default();
        headset.script(script);
        let process = Process::new();
        let game = Game::new(process.id(), software_card(), EYE, PANEL);
        let (vr, lines) = start(&headset, vec![process.id()], patience);
        Rig { vr, headset, game, process, lines }
    }

    fn pid(&self) -> u32 {
        self.process.id()
    }

    fn view(&mut self) -> share::View {
        self.game.view().expect("the game is told where the head is")
    }

    /// Shows a picture of the world drawn from the view `id`.
    fn draw(&mut self, id: u64) {
        self.draw_with(Drawn { id, fov: DRAWN_AT, hud: None });
    }

    fn draw_with(&mut self, drawn: Drawn) {
        let slot = self.game.free();
        self.game.paint(slot, RED, BLUE, GREEN);
        self.game.show(slot, Some(drawn));
    }

    fn draw_flat(&mut self) {
        let slot = self.game.free();
        self.game.paint(slot, RED, BLUE, GREEN);
        self.game.show(slot, None);
    }

    /// A frame with the headset at `head`, and the view the game gets of it.
    fn look(&mut self, head: Posef) -> share::View {
        self.headset.head(head);
        self.headset.frame();
        self.view()
    }

    /// The runtime says these, and HeadStart has heard them by the frame after this one.
    fn hears<const N: usize>(&self, states: [S; N]) {
        for state in states {
            self.headset.say(Said::State(state));
        }
        self.headset.frame();
    }

    #[track_caller]
    fn is(&self, state: State) {
        assert_eq!(self.vr.state(), state);
    }

    fn becomes(&self, state: State) {
        until(&format!("it is {state:?}"), || self.vr.state() == state);
    }

    fn said(&self, what: &str) -> usize {
        self.lines.lock().unwrap().iter().filter(|l| l.contains(what)).count()
    }

    /// Stops it, and looks that everything went as OpenXR has it and that the game knows.
    fn end(mut self) {
        self.headset.run_free();
        self.vr.stop();
        assert!(self.vr.wait(Duration::from_secs(20)), "it does not end: {:?}", self.headset.calls());
        self.headset.assert_left();
        if let Some(view) = self.game.view() {
            assert!(!view.up, "the game is told that VR is not up any more");
        }
    }
}

#[track_caller]
fn until(what: &str, mut done: impl FnMut() -> bool) {
    let end = Instant::now() + Duration::from_secs(20);
    while !done() {
        assert!(Instant::now() < end, "waited in vain until {what}");
        std::thread::sleep(Duration::from_millis(5));
    }
}

#[test]
fn a_game_that_looks_while_the_head_is_written_still_learns_where_it_is() {
    let process = Process::new();
    let pid = process.id();
    let mut game = Game::new(pid, software_card(), EYE, PANEL);
    let eye = share::Eye { from_head: Posef::IDENTITY, fov: FOV[0] };
    let view = share::View { up: true, id: 1, head: Posef::IDENTITY, raise: 0, eyes: [eye, eye], panel: Quaternionf::IDENTITY, size: EYE, turn_at: 0.5 };
    let block = share::ViewBlock::make(pid).unwrap();
    block.show(&view);
    let done = std::sync::atomic::AtomicBool::new(false);
    std::thread::scope(|s| {
        let done = &done;
        s.spawn(move || {
            while !done.load(std::sync::atomic::Ordering::Relaxed) {
                for _ in 0..50 {
                    block.show(&view);
                }
                std::thread::yield_now();
            }
        });
        let missed = (0..20_000).filter(|_| game.view().is_none()).count();
        done.store(true, std::sync::atomic::Ordering::Relaxed);
        assert_eq!(missed, 0);
    });
}

fn all(size: (u32, u32), rgba: [u8; 4]) -> Pixels {
    Pixels { width: size.0, height: size.1, rgba: vec![rgba; (size.0 * size.1) as usize] }
}

/// The frame shows the world drawn with the headset at `head`, the right picture to each eye.
#[track_caller]
fn assert_world(frame: &Frame, head: &Posef) {
    assert_world_of(frame, head, EYE);
}

#[track_caller]
fn assert_world_of(frame: &Frame, head: &Posef, size: (u32, u32)) {
    let Some(Layer::World { eyes: shown, flags }) = frame.layers.first() else { panic!("no world in {frame:?}") };
    assert_eq!(*flags, CompositionLayerFlags::EMPTY);
    for (e, colour) in [RED, BLUE].into_iter().enumerate() {
        let (pose, fov, pixels) = &shown[e];
        let want = pose::within(head, &eyes()[e]);
        assert!(same(pose, &want), "eye {e} is at {pose:?}, not {want:?}");
        assert_eq!(*fov, DRAWN_AT[e]);
        assert_eq!(*pixels, all(size, colour), "eye {e}");
    }
}

/// The frame shows a flat picture and nothing else, `DISTANCE` in front of `centre`.
#[track_caller]
fn assert_flat(frame: &Frame, centre: &Posef) {
    let want = pose::in_front(centre, crate::screen::DISTANCE);
    let [Layer::Panel { seen_by: EyeVisibility::LEFT, pose: left, metres, pixels: seen_left, .. }, Layer::Panel { seen_by: EyeVisibility::RIGHT, pose: right, pixels: seen_right, metres: also, .. }] =
        &frame.layers[..]
    else {
        panic!("no screen in {frame:?}")
    };
    assert!(same(left, &want) && same(right, &want), "{left:?} is not {want:?}");
    assert_eq!((*metres, metres), ((2.8, 2.8 * 4.0 / 6.0), also));
    assert_eq!((seen_left, seen_right), (&all(EYE, RED), &all(EYE, BLUE)));
}

/// The HUD's panel is at `want`, with the whole of its picture on it.
#[track_caller]
fn assert_hud(frame: &Frame, want: &Posef) {
    let [Layer::World { .. }, Layer::Panel { pose, pixels, .. }] = &frame.layers[..] else { panic!("no panel in {frame:?}") };
    assert!(same(pose, want), "{pose:?} is not {want:?}");
    assert_eq!(*pixels, all(PANEL, GREEN));
}

fn turned_left(x: f32, y: f32, z: f32, degrees: f32) -> Posef {
    at(x, y, z, about(UP, degrees))
}

#[test]
fn a_game_is_told_where_the_head_is_from_the_centre_and_what_each_eye_sees() {
    let mut rig = Rig::new();
    let centre = turned_left(1.0, 1.5, 2.0, 90.0);
    let first = rig.look(centre);
    assert!(first.up && first.id != 0, "{first:?}");
    assert_eq!(first.size, EYE);
    assert!(same(&first.head, &centre), "{first:?}");
    for e in [0, 1] {
        assert!(same(&first.eyes[e].from_head, &eyes()[e]), "{first:?}");
        assert_eq!(first.eyes[e].fov, FOV[e]);
    }
    let then = rig.look(turned_left(0.5, 1.6, 2.0, 120.0));
    assert_eq!(then.id, first.id + 1);
    assert!(same(&then.head, &turned_left(0.5, 1.6, 2.0, 120.0)), "{then:?}");
    rig.is(State::Waiting);
    rig.end();
}

#[test]
fn a_game_is_asked_for_a_part_of_the_size_from_the_next_view_on() {
    let mut rig = Rig::with(|s| s.size = (160, 120));
    assert_eq!(rig.look(Posef::IDENTITY).size, (160, 120));
    rig.vr.draw_at(Resolution::Percent(80), vec![]);
    rig.headset.frame();
    let view = rig.look(Posef::IDENTITY);
    assert_eq!((view.up, view.size), (true, (128, 96)));
    assert_eq!(rig.said("is asked for 128x96"), 1);
    rig.vr.draw_at(Resolution::Percent(100), vec![]);
    rig.headset.frame();
    assert_eq!(rig.look(Posef::IDENTITY).size, (160, 120));
    rig.end();
}

#[test]
fn a_game_is_told_how_far_the_aim_goes_before_the_view_turns() {
    let mut rig = Rig::with(|_| {});
    assert_eq!(rig.look(Posef::IDENTITY).turn_at, 15f32.to_radians());
    for degrees in [0, 50] {
        rig.vr.turn_at(degrees);
        rig.headset.frame();
        assert_eq!(rig.look(Posef::IDENTITY).turn_at, (degrees as f32).to_radians());
    }
    rig.end();
}

#[test]
fn a_game_is_told_of_a_head_that_is_higher_and_its_picture_is_shown_where_the_head_is() {
    let mut rig = Rig::with(|_| {});
    let head = at(0.1, -0.05, 0.2, about(UP, 30.0));
    assert_eq!(rig.look(head).raise, 0);
    rig.vr.raise(20, vec![]);
    rig.headset.frame();
    rig.headset.pass(400_000_000);
    let view = rig.look(head);
    assert_eq!(view.raise, 200);
    assert!(same(&view.head, &at(0.1, 0.15, 0.2, about(UP, 30.0))), "{view:?}");
    for e in [0, 1] {
        assert!(same(&view.eyes[e].from_head, &eyes()[e]), "{view:?}");
    }
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &head);
    let pid = rig.pid();
    rig.vr.raise(20, vec![pid]);
    rig.headset.frame();
    rig.headset.pass(400_000_000);
    let seated = rig.look(head);
    assert_eq!(seated.raise, 0);
    assert!(same(&seated.head, &head), "{seated:?}");
    // One that loses its window is not said to be seated any more.
    rig.vr.raise(20, vec![]);
    rig.headset.frame();
    rig.headset.pass(400_000_000);
    assert_eq!(rig.look(head).raise, 0);
    rig.end();
}

#[test]
fn a_game_that_starts_with_the_setting_on_is_raised_at_once_and_a_change_of_it_takes_a_third_of_a_second() {
    let mut rig = Rig::with(|s| s.period = 10_000_000);
    rig.vr.raise(30, vec![]);
    rig.headset.frame();
    let mut was = rig.look(Posef::IDENTITY).raise;
    rig.vr.raise(0, vec![]);
    let (mut frames, mut most) = (0, 0);
    while was > 0 {
        let view = rig.look(Posef::IDENTITY);
        assert!(view.raise <= was && (view.head.position.y - f32::from(view.raise) / 1000.0).abs() < 1e-6, "{view:?}");
        (frames, most, was) = (frames + 1, most.max(was - view.raise), view.raise);
        assert!(frames < 50, "it is still {was} mm up");
    }
    assert!((30..=38).contains(&frames) && most <= 20, "{frames} frames, {most} mm in one");
    rig.end();
}

/// An engine has nothing but a flat picture while it makes what it draws the eyes into.
#[test]
fn the_world_stays_round_the_player_while_a_game_makes_pictures_of_another_size() {
    let mut rig = Rig::with(|s| s.size = (160, 120));
    rig.game.resize((160, 120));
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world_of(&rig.headset.frame(), &Posef::IDENTITY, (160, 120));
    rig.vr.draw_at(Resolution::Percent(80), vec![]);
    rig.headset.frame();
    rig.headset.frame();
    rig.draw_flat();
    for _ in 0..5 {
        assert_world_of(&rig.headset.frame(), &Posef::IDENTITY, (160, 120));
    }
    rig.is(State::Inside(rig.pid()));
    rig.game.resize(EYE);
    // One that has none for so long has none, as in its menu.
    rig.headset.pass(3 * SECOND);
    rig.draw_flat();
    rig.headset.frame();
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn eyes_smaller_than_the_headset_asks_for_are_made_as_large_as_that_and_nothing_else_is() {
    let mut rig = Rig::with(|s| s.size = (160, 120));
    let draw = |rig: &mut Rig, size| {
        rig.game.resize(size);
        let view = rig.look(Posef::IDENTITY);
        rig.draw_with(Drawn { id: view.id, fov: DRAWN_AT, hud: Some(view.id) });
        let frame = rig.headset.frame();
        assert_world_of(&frame, &Posef::IDENTITY, (160, 120));
        let Some(Layer::Panel { pixels, .. }) = frame.layers.get(1) else { panic!("no HUD in {frame:?}") };
        assert_eq!(*pixels, all(PANEL, GREEN));
    };
    let made = "vr: FSR 1 makes the game's pictures as large";
    draw(&mut rig, (160, 120));
    assert_eq!(rig.said(made), 0);
    draw(&mut rig, (128, 96));
    draw(&mut rig, (96, 72));
    assert_eq!(rig.said(made), 1);
    rig.game.resize(EYE);
    rig.draw_flat();
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    draw(&mut rig, (128, 96));
    assert_eq!(rig.said(made), 1);
    // Off at all of the size, and once the game takes its picture back.
    draw(&mut rig, (160, 120));
    draw(&mut rig, (128, 96));
    assert_eq!(rig.said(made), 2);
    rig.game.show_none();
    rig.headset.frame();
    rig.headset.frame();
    draw(&mut rig, (128, 96));
    assert_eq!(rig.said(made), 3);
    rig.end();
}

#[test]
fn eyes_that_cannot_be_made_larger_are_shown_as_they_are_and_that_is_said_once() {
    // Both eyes of it in one picture are wider than Direct3D 11 promises any.
    let mut rig = Rig::with(|s| s.size = (8200, 24));
    rig.game.resize((40, 12));
    for _ in 0..3 {
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        assert_world_of(&rig.headset.frame(), &Posef::IDENTITY, (40, 12));
    }
    assert_eq!((rig.said("vr: FSR 1 cannot"), rig.said("vr: FSR 1 makes")), (1, 0));
    rig.end();
}

#[test]
fn a_flat_picture_is_shown_at_once_after_the_eyes_of_the_new_size_are_there() {
    // 80% of it is what assert_flat looks for.
    let mut rig = Rig::with(|s| s.size = (160, 120));
    let draw = |rig: &mut Rig, size| {
        rig.game.resize(size);
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        rig.headset.frame();
        rig.is(State::Inside(rig.pid()));
    };
    draw(&mut rig, (160, 120));
    rig.vr.draw_at(Resolution::Percent(80), vec![]);
    rig.headset.frame();
    // One that is still of the old size, and what the game has between the two.
    draw(&mut rig, (160, 120));
    rig.draw_flat();
    rig.headset.frame();
    rig.is(State::Inside(rig.pid()));
    draw(&mut rig, (128, 96));
    rig.draw_flat();
    rig.headset.frame();
    rig.headset.frame();
    rig.is(State::Flat(rig.pid()));
    rig.end();
}

#[test]
fn a_flat_picture_is_shown_at_once_where_the_size_stays() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.draw_flat();
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

/// A card that is nearly full with each of the games in `HEAVY`.
struct Full;
static HEAVY: Mutex<Vec<u32>> = Mutex::new(Vec::new());

impl card::Counters for Full {
    fn read(&mut self) -> Result<Vec<card::Reading>, String> {
        let warp = unsafe {
            use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIAdapter1, IDXGIFactory4};
            CreateDXGIFactory1::<IDXGIFactory4>().unwrap().EnumWarpAdapter::<IDXGIAdapter1>().unwrap().GetDesc1().unwrap().AdapterLuid
        };
        let of = |pid: &u32| (format!("pid_{pid}_luid_0x{:08X}_0x{:08X}_phys_0_eng_0_engtype_3D", warp.HighPart, warp.LowPart), 95.0);
        Ok(HEAVY.lock().unwrap().iter().map(of).collect())
    }
}

/// A game that keeps the card busy, after Automatic has made its eyes smaller for that. The runtime makes its frames twice as
/// long, as for a game that is late, and says that the headset has not changed.
fn held_up() -> Rig {
    let headset = Runtime::default();
    headset.script(|s| (s.size, s.period, s.rate, s.looks) = ((1000, 1000), 22_222_222, Some(90.0), false));
    let process = Process::new();
    HEAVY.lock().unwrap().push(process.id());
    let game = Game::new(process.id(), software_card(), EYE, PANEL);
    let lines = Arc::new(Mutex::new(Vec::new()));
    let kept = lines.clone();
    let log = Box::new(move |line: &str| kept.lock().unwrap().push(line.to_string()));
    let vr = Vr::with(PATIENT, || Ok(Box::new(Full)), headset.entry(), vec![process.id()], log).unwrap();
    vr.draw_at(Resolution::Automatic, vec![]);
    let mut rig = Rig { vr, headset, game, process, lines };
    // Smaller ones would be made larger, which the software card takes long over.
    rig.game.resize((1000, 1000));
    rig.draw_flat();
    assert_eq!(rig.look(Posef::IDENTITY).size, (1000, 1000));
    let from = Instant::now();
    while rig.view().size == (1000, 1000) {
        assert!(from.elapsed() < Duration::from_secs(30), "{:?}", rig.lines.lock().unwrap());
        let view = rig.view();
        rig.draw(view.id);
        rig.headset.frame();
        std::thread::sleep(Duration::from_millis(15));
    }
    // How much smaller goes by how many pictures a busy PC let through, and size.rs has tests of that.
    assert_eq!(rig.said("% of the headset's frames had a new picture, and the graphics card was 95% busy with it at 100%"), 1, "{:?}", rig.lines.lock().unwrap());
    rig
}

#[test]
fn a_game_that_automatic_is_not_for_keeps_all_of_the_size_while_it_runs() {
    let mut rig = held_up();
    rig.vr.draw_at(Resolution::Automatic, vec![rig.pid()]);
    until("it is all of the size", || {
        rig.headset.frame();
        rig.view().size == (1000, 1000)
    });
    // As while the list of games leaves it out for a moment.
    rig.vr.draw_at(Resolution::Automatic, vec![]);
    let from = Instant::now();
    while from.elapsed() < Duration::from_secs(9) {
        let view = rig.view();
        assert_eq!(view.size, (1000, 1000));
        rig.draw(view.id);
        rig.headset.frame();
        std::thread::sleep(Duration::from_millis(15));
    }
    rig.vr.draw_at(Resolution::Percent(80), vec![]);
    until("the player's own word counts for it", || {
        rig.headset.frame();
        rig.view().size == (800, 800)
    });
    rig.end();
}

#[test]
fn a_game_the_card_holds_up_is_asked_for_smaller_pictures_by_itself() {
    let mut rig = held_up();
    // A session that is lost does not have it start over.
    let share::View { id, size, .. } = rig.view();
    rig.headset.script(|s| s.fails.insert("xrEndFrame", Xr::ERROR_SESSION_LOST));
    rig.headset.run_free();
    rig.headset.called("xrBeginSession", 2);
    until("the head is found again", || rig.game.view().is_some_and(|v| v.up && v.id > id));
    assert_eq!(rig.view().size, size);
    // The player says how large instead, and after that has it left to HeadStart from the start.
    rig.vr.draw_at(Resolution::Percent(100), vec![]);
    until("it is all of the size", || rig.view().size == (1000, 1000));
    rig.vr.draw_at(Resolution::Automatic, vec![]);
    let id = rig.view().id;
    until("there are more views", || rig.view().id > id + 5);
    assert_eq!(rig.view().size, (1000, 1000));
    rig.end();
}

#[test]
fn a_pc_that_does_not_say_how_busy_the_card_is_has_all_of_the_size_and_the_log_says_why() {
    let mut rig = Rig::with(|s| s.looks = false);
    rig.vr.draw_at(Resolution::Automatic, vec![]);
    until("it is said", || {
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        rig.said("cannot be read, so the size of the pictures stays as it is until it can: no such counter") == 1
    });
    for _ in 0..20 {
        let view = rig.look(Posef::IDENTITY);
        assert_eq!(view.size, EYE);
        rig.draw(view.id);
    }
    assert_eq!(rig.said("no such counter"), 1);
    rig.end();
}

/// The one thing in the frame is the panel that `text` is written on, in front of the centre.
#[track_caller]
fn assert_notice(frame: &Frame, text: &str) {
    let [Layer::Panel { seen_by: EyeVisibility::BOTH, pose, pixels, .. }] = &frame.layers[..] else { panic!("no message in {frame:?}") };
    assert!(same(pose, &pose::in_front(&Posef::IDENTITY, crate::screen::DISTANCE)), "{pose:?}");
    let want = Pixels { width: notice::SIZE.0, height: notice::SIZE.1, rgba: notice::drawn(text).unwrap() };
    assert!(*pixels == want, "the message is another");
}

#[test]
fn the_headset_says_so_when_a_game_has_no_picture_and_is_the_players_again_after_a_while() {
    let mut rig = Rig::unpictured(Patience { notice: Duration::from_secs(3), deserted: Duration::from_millis(50), ..PATIENT }, |_| {});
    let pid = rig.pid();
    let since = Instant::now();
    rig.vr.notices([(pid, "No picture".to_string())].into(), &Told::default());
    let first = rig.look(Posef::IDENTITY);
    assert!(first.up, "the game is told of the headset all the same");
    assert_notice(&rig.headset.frame(), "No picture");
    // Every frame has the whole of it, so that nothing of an earlier one is left in the headset.
    assert_notice(&rig.headset.frame(), "No picture");
    rig.is(State::NoPicture(pid));
    rig.headset.run_free();
    rig.becomes(State::Waiting);
    assert!(since.elapsed() >= Duration::from_secs(3), "{:?}", since.elapsed());
    until("the session is ended", || rig.said("so the session is ended") == 1);
    std::thread::sleep(Duration::from_millis(300));
    assert_eq!(rig.said("looking for the headset"), 1, "it is told once");
    rig.vr.stop();
    assert!(rig.vr.wait(Duration::from_secs(20)));
}

/// The player joins someone else's server from a menu that was in the headset.
#[test]
fn the_headset_says_why_a_game_took_its_picture_back() {
    let mut rig = Rig::unpictured(Patience { notice: Duration::from_millis(400), ..PATIENT }, |_| {});
    let (pid, told) = (rig.pid(), Told::default());
    rig.headset.run_free();
    rig.draw_flat();
    rig.becomes(State::Flat(pid));
    rig.vr.notices([(pid, "Someone else's server".to_string())].into(), &told);
    std::thread::sleep(LOOK_EVERY * 2);
    rig.is(State::Flat(pid));
    rig.game.show_none();
    rig.becomes(State::NoPicture(pid));
    rig.becomes(State::Waiting);
    // Home again, and to the next server.
    rig.vr.notices(BTreeMap::new(), &told);
    rig.draw_flat();
    rig.becomes(State::Flat(pid));
    rig.vr.notices([(pid, "Someone else's server".to_string())].into(), &told);
    rig.game.show_none();
    rig.becomes(State::Waiting);
    std::thread::sleep(LOOK_EVERY * 3);
    rig.is(State::Waiting);
    rig.end();
}

/// The game's window is gone for a moment, so HeadStart leaves it out, and looks at it anew once it is back.
#[test]
fn nobody_is_told_twice_of_a_game_that_was_away_for_a_moment() {
    let patience = Patience { notice: Duration::from_millis(300), deserted: Duration::from_millis(50), ..PATIENT };
    let mut rig = Rig::unpictured(patience, |_| {});
    let (pid, told) = (rig.pid(), Told::default());
    let notices = || [(pid, "No picture".to_string())].into();
    rig.vr.notices(notices(), &told);
    rig.look(Posef::IDENTITY);
    assert_notice(&rig.headset.frame(), "No picture");
    rig.headset.run_free();
    rig.becomes(State::Waiting);
    until("the session is ended", || rig.said("so the session is ended") == 1);
    rig.vr.games(vec![]);
    std::thread::sleep(LOOK_EVERY * 3);
    rig.vr.games(vec![pid]);
    std::thread::sleep(LOOK_EVERY * 5);
    assert_eq!(rig.said("looking for the headset"), 1);
    rig.vr.stop();
    assert!(rig.vr.wait(Duration::from_secs(20)));

    let (mut next, lines) = start(&rig.headset, vec![pid], patience);
    next.notices(notices(), &told);
    std::thread::sleep(LOOK_EVERY * 5);
    assert_eq!(next.state(), State::Waiting);
    assert!(!lines.lock().unwrap().iter().any(|l| l.contains("looking for the headset")));
    // A process that is new under the same number is another game.
    told.retain(|_| false);
    until("the headset is looked for", || lines.lock().unwrap().iter().any(|l| l.contains("looking for the headset")));
    next.stop();
    assert!(next.wait(Duration::from_secs(20)));
}

#[test]
fn closing_the_message_in_the_headset_leaves_the_game_to_be_shown_once_it_has_a_picture() {
    let mut rig = Rig::unpictured(Patience { deserted: Duration::from_millis(50), ..PATIENT }, |_| {});
    let pid = rig.pid();
    rig.vr.notices([(pid, "No picture".to_string())].into(), &Told::default());
    rig.look(Posef::IDENTITY);
    assert_notice(&rig.headset.frame(), "No picture");
    rig.hears([S::STOPPING, S::EXITING]);
    rig.headset.run_free();
    until("the message is closed", || rig.said("the player closed the message") == 1);
    rig.becomes(State::Waiting);
    std::thread::sleep(LOOK_EVERY * 5);
    rig.is(State::Waiting);
    rig.draw_flat();
    rig.becomes(State::Flat(pid));
    rig.end();
}

#[test]
fn a_message_nobody_puts_a_headset_on_for_is_given_up() {
    let mut rig = Rig::unpictured(Patience { unread: Duration::from_millis(400), deserted: Duration::from_millis(50), ..PATIENT }, |s| s.headset = false);
    rig.vr.notices([(rig.pid(), "No picture".to_string())].into(), &Told::default());
    rig.becomes(State::NoHeadset);
    rig.becomes(State::Waiting);
    let calls = rig.headset.calls().len();
    std::thread::sleep(RETRY + Duration::from_millis(500));
    assert_eq!(rig.headset.calls().len(), calls, "the headset is still looked for");
    rig.vr.stop();
    assert!(rig.vr.wait(Duration::from_secs(20)));
}

#[test]
fn a_game_whose_pictures_cannot_be_read_is_not_said_to_have_none() {
    let mut rig = Rig::unpictured(Patience { deserted: Duration::from_millis(50), ..PATIENT }, |_| {});
    rig.game.reads = VIEW_VERSION + 1;
    rig.game.say(1, 0, None, 0);
    until("the other version is said", || matches!(rig.vr.state(), State::OtherVersion(_)));
    rig.vr.notices([(rig.pid(), "No picture".to_string())].into(), &Told::default());
    std::thread::sleep(LOOK_EVERY * 4);
    assert!(matches!(rig.vr.state(), State::OtherVersion(_)), "{:?}", rig.vr.state());
    assert!(rig.headset.calls().is_empty());
    rig.vr.stop();
    assert!(rig.vr.wait(Duration::from_secs(20)));
}

#[test]
fn a_picture_takes_the_place_of_what_is_said_of_having_none() {
    let mut rig = Rig::unpictured(PATIENT, |_| {});
    let pid = rig.pid();
    rig.vr.notices([(pid, "No picture".to_string())].into(), &Told::default());
    rig.look(Posef::IDENTITY);
    assert_notice(&rig.headset.frame(), "No picture");
    let view = rig.view();
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::Inside(pid));
    // It may be loading something now, and does have pictures.
    rig.game.show_none();
    assert!(rig.headset.frame().layers.is_empty());
    rig.is(State::Waiting);
    rig.end();
}

#[test]
fn a_picture_drawn_from_an_older_view_goes_out_with_the_eyes_of_that_view() {
    let mut rig = Rig::new();
    let drawn_from = turned_left(0.1, 1.6, 0.2, 20.0);
    rig.look(Posef::IDENTITY);
    let view = rig.look(drawn_from);
    for i in 0..5 {
        rig.headset.head(turned_left(0.0, 1.6, 0.0, 20.0 + 10.0 * i as f32));
        rig.headset.frame();
    }
    rig.draw(view.id);
    let frame = rig.headset.frame();
    assert_world(&frame, &drawn_from);
    assert_eq!(frame.layers.len(), 1, "it said it has no HUD");
    rig.is(State::Inside(rig.pid()));
    rig.end();
}

#[test]
fn a_game_slower_than_the_headset_has_its_last_picture_shown_where_it_was_drawn() {
    let mut rig = Rig::new();
    let heads: Vec<Posef> = (0..12).map(|i| turned_left(0.01 * i as f32, 1.6, 0.0, 3.0 * i as f32)).collect();
    let (mut drawn, mut shown) = (None, None);
    for (i, head) in heads.iter().enumerate() {
        rig.headset.head(*head);
        let frame = rig.headset.frame();
        match shown {
            Some(from) => assert_world(&frame, &heads[from]),
            None => assert!(frame.layers.is_empty()),
        }
        // One picture for three frames, and a frame late.
        if i % 3 == 0 {
            drawn = Some((i, rig.view().id));
        } else if i % 3 == 1 {
            let (from, id) = drawn.unwrap();
            rig.draw(id);
            shown = Some(from);
        }
    }
    rig.end();
}

#[test]
fn the_hud_stands_on_a_panel_of_its_own_in_front_of_the_centre() {
    let mut rig = Rig::new();
    let centre = Posef::IDENTITY;
    let view = rig.look(centre);
    rig.draw_with(Drawn { id: view.id, fov: DRAWN_AT, hud: Some(view.id) });
    rig.headset.frame();
    rig.headset.head(turned_left(1.0, 1.7, 0.0, -30.0));
    let frame = rig.headset.frame();
    assert_world(&frame, &centre);
    let [_, Layer::Panel { seen_by, pose, metres, pixels, flags }] = &frame.layers[..] else { panic!("no panel in {frame:?}") };
    assert_eq!((*seen_by, *metres, *flags), (EyeVisibility::BOTH, (2.8, 2.8 * 3.0 / 8.0), CompositionLayerFlags::BLEND_TEXTURE_SOURCE_ALPHA));
    assert!(same(pose, &pose::in_front(&centre, 2.0)), "{pose:?}");
    assert_eq!(*pixels, all(PANEL, GREEN));
    assert_eq!(view.panel, Quaternionf::IDENTITY);
    rig.draw(view.id);
    assert_eq!(rig.headset.frame().layers.len(), 1, "the HUD goes with the picture that has none");
    rig.end();
}

/// The turn a game is told, as a turn of the panel about `centre`.
fn panel_at(centre: &Posef, view: &share::View) -> Posef {
    pose::in_front(&pose::within(centre, &at(0.0, 0.0, 0.0, view.panel)), 2.0)
}

#[test]
fn the_hud_comes_to_where_the_player_looks_and_stands_where_the_view_it_was_laid_out_by_has_it() {
    let mut rig = Rig::new();
    let centre = Posef::IDENTITY;
    rig.look(centre);
    let down = pose::within(&centre, &at(0.0, 0.0, 0.0, pose::facing(0.0, -45.0)));
    let mut views = Vec::new();
    for _ in 0..90 {
        views.push(rig.look(down));
    }
    let end = views[89].panel;
    assert!(same(&at(0.0, 0.0, 0.0, end), &at(0.0, 0.0, 0.0, pose::facing(0.0, -45.0))), "{end:?}");
    // The world of one view with the HUD of another, both while the panel was on its way.
    let (hud, world) = (rig.view(), rig.look(centre));
    let on_its_way = rig.look(centre);
    assert!(!same(&panel_at(&centre, &hud), &panel_at(&centre, &on_its_way)));
    for by in [hud, world, on_its_way] {
        rig.draw_with(Drawn { id: on_its_way.id, fov: DRAWN_AT, hud: Some(by.id) });
        let frame = rig.headset.frame();
        assert_world(&frame, &centre);
        assert_hud(&frame, &panel_at(&centre, &by));
    }
    // It stays there with its picture, however far the panel has gone since.
    for _ in 0..90 {
        rig.look(centre);
    }
    assert_hud(&rig.headset.frame(), &panel_at(&centre, &on_its_way));
    let home = rig.view();
    assert_eq!(home.panel, Quaternionf::IDENTITY);
    rig.draw_with(Drawn { id: home.id, fov: DRAWN_AT, hud: Some(home.id) });
    assert_hud(&rig.headset.frame(), &pose::in_front(&centre, 2.0));
    rig.end();
}

#[test]
fn the_hud_stays_where_it_is_while_the_head_is_further_from_the_centre_than_the_panel() {
    let mut rig = Rig::new();
    rig.look(Posef::IDENTITY);
    let back = |rig: &mut Rig, metres: f32, looks: Quaternionf| (0..90).map(|_| rig.look(at(0.0, 0.0, metres, looks)).panel).last().unwrap();
    let is = |panel: Quaternionf, want: Quaternionf| assert!(same(&at(0.0, 0.0, 0.0, panel), &at(0.0, 0.0, 0.0, want)), "{panel:?} is not {want:?}");
    for metres in [1.0, 1.5, 2.0, 2.1, 3.0] {
        assert_eq!(back(&mut rig, metres, Quaternionf::IDENTITY), Quaternionf::IDENTITY, "{metres} m back");
    }
    // Looking away out there does not take it along, and it does come once they have stepped in.
    let aside = pose::facing(100.0, 0.0);
    assert_eq!(back(&mut rig, 2.1, aside), Quaternionf::IDENTITY);
    is(back(&mut rig, 0.0, aside), aside);
    is(back(&mut rig, 2.1, Quaternionf::IDENTITY), aside);
    rig.end();
}

#[test]
fn a_hud_laid_out_by_a_view_nobody_gave_is_where_the_worlds_view_has_it() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    for hud in [view.id + 1000, 0, view.id] {
        rig.draw_with(Drawn { id: view.id, fov: DRAWN_AT, hud: Some(hud) });
        let frame = rig.headset.frame();
        assert_world(&frame, &Posef::IDENTITY);
        assert_hud(&frame, &pose::in_front(&Posef::IDENTITY, 2.0));
    }
    assert_eq!(rig.said("the game's HUD was laid out from a view"), 1);
    rig.end();
}

/// A slow game's HUD is of a View from before the runtime moved the centre and did not say where to.
#[test]
fn a_hud_from_before_a_lost_centre_does_not_take_the_world_with_it() {
    let mut rig = Rig::new();
    let head = turned_left(0.2, 1.6, 0.1, 25.0);
    let old = rig.look(head);
    rig.headset.say(Said::Moved { at: rig.headset.next_time(), to: None });
    rig.headset.frame();
    rig.headset.frame();
    let since = rig.view();
    rig.draw_with(Drawn { id: since.id, fov: DRAWN_AT, hud: Some(old.id) });
    let frame = rig.headset.frame();
    assert_world(&frame, &head);
    assert_hud(&frame, &panel_at(&Posef::IDENTITY, &since));
    rig.end();
}

#[test]
fn a_flat_picture_stands_on_the_screen_and_the_world_comes_back_after_it() {
    let mut rig = Rig::new();
    let centre = turned_left(0.0, 1.2, 0.5, 60.0);
    let view = rig.look(centre);
    rig.headset.head(turned_left(0.3, 1.2, 0.5, 10.0));
    rig.draw_flat();
    let first = rig.headset.frame();
    let centre = Posef::IDENTITY;
    rig.headset.head(turned_left(0.0, 1.0, 0.0, 0.0));
    rig.draw_flat();
    for frame in [first, rig.headset.frame()] {
        assert_flat(&frame, &centre);
    }
    rig.is(State::Flat(rig.pid()));
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &turned_left(0.0, 1.2, 0.5, 60.0));
    rig.is(State::Inside(rig.pid()));
    rig.end();
}

#[test]
fn a_game_with_version_1_of_the_layout_is_shown_flat() {
    let mut rig = Rig::new();
    let centre = turned_left(0.0, 1.2, 0.5, 60.0);
    let view = rig.look(centre);
    let slot = rig.game.free();
    rig.game.paint(slot, RED, BLUE, GREEN);
    rig.game.finish();
    let handle = rig.game.handle(slot);
    rig.game.say(1, handle, Some(Drawn { id: view.id, fov: DRAWN_AT, hud: Some(view.id) }), 5);
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::OnScreen(rig.pid()));
    rig.end();
}

#[test]
fn a_game_that_stands_still_keeps_its_last_picture_up_until_it_takes_it_back() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    assert!(rig.headset.frame().layers.is_empty());
    rig.is(State::Waiting);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.head(turned_left(0.1, 0.0, 0.0, 20.0));
    for _ in 0..3 {
        rig.headset.pass(60 * SECOND);
        assert_world(&rig.headset.frame(), &Posef::IDENTITY);
        rig.is(State::Inside(rig.pid()));
    }
    let id = rig.view().id;
    rig.draw(id);
    assert_world(&rig.headset.frame(), &turned_left(0.1, 0.0, 0.0, 20.0));
    rig.game.show_none();
    assert!(rig.headset.frame().layers.is_empty(), "the game took it back");
    rig.is(State::Waiting);
    rig.end();
}

#[test]
fn a_game_that_ends_leaves_the_session_up_with_nothing_in_it() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.process.end();
    assert!(rig.headset.frame().layers.is_empty(), "its textures are still there, and it is not");
    rig.is(State::Waiting);
    assert!(rig.headset.frame().layers.is_empty());
    assert!(!rig.headset.calls().contains(&"xrEndSession"));
    rig.end();
}

#[test]
fn a_game_that_changes_the_size_of_its_picture_is_shown_at_the_new_one() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.game.resize((10, 7));
    rig.draw(view.id);
    let frame = rig.headset.frame();
    let [Layer::World { eyes, .. }] = &frame.layers[..] else { panic!("no world in {frame:?}") };
    assert_eq!((&eyes[0].2, &eyes[1].2), (&all((10, 7), RED), &all((10, 7), BLUE)));
    rig.game.resize(EYE);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn a_centre_moved_by_the_runtime_leaves_older_pictures_where_they_were_in_the_room() {
    let mut rig = Rig::new();
    let before = turned_left(0.2, 1.6, 0.1, 25.0);
    let older = rig.look(before);
    // The place everything counts from goes here, two frames on.
    let moved = turned_left(0.5, 0.0, -1.0, 40.0);
    rig.headset.say(Said::Moved { at: openxr::Time::from_nanos(rig.headset.next_time().as_nanos() + 10_000_000), to: Some(moved) });
    let still = turned_left(0.3, 1.6, 0.1, 25.0);
    let last = rig.look(still);
    rig.draw_with(Drawn { id: older.id, fov: DRAWN_AT, hud: Some(older.id) });
    let head = pose::seen_from(&moved, &still);
    let now = rig.look(head);
    assert!(same(&now.head, &head), "the runtime was asked for a new centre: {now:?}");
    let frame = rig.headset.frame();
    assert_world(&frame, &pose::seen_from(&moved, &before));
    assert_hud(&frame, &pose::seen_from(&moved, &panel_at(&Posef::IDENTITY, &older)));
    rig.draw_with(Drawn { id: last.id, fov: DRAWN_AT, hud: Some(older.id) });
    let frame = rig.headset.frame();
    assert_world(&frame, &pose::seen_from(&moved, &still));
    assert_hud(&frame, &pose::seen_from(&moved, &panel_at(&Posef::IDENTITY, &older)));
    rig.draw(now.id);
    assert_world(&rig.headset.frame(), &head);

    // Told of late: the view of that very frame already counts from the new place.
    let at = rig.headset.frame().time;
    let since = rig.view();
    rig.headset.say(Said::Moved { at, to: Some(moved) });
    rig.headset.frame();
    rig.draw(since.id);
    assert_world(&rig.headset.frame(), &head);

    // Where it goes is not known: what was drawn before can be placed nowhere.
    rig.headset.say(Said::Moved { at: rig.headset.next_time(), to: None });
    rig.headset.frame();
    assert!(rig.headset.frame().layers.is_empty(), "it hears of it a frame late");
    rig.draw(since.id);
    assert!(rig.headset.frame().layers.is_empty());
    let id = rig.view().id;
    rig.draw(id);
    assert_world(&rig.headset.frame(), &head);
    rig.end();
}

/// As Virtual Desktop's runtime tells of it: as of a moment ago, and not where to.
#[test]
fn a_centre_moved_no_one_knows_where_and_told_of_late_leaves_no_older_picture_up() {
    let mut rig = Rig::new();
    let first = rig.look(Posef::IDENTITY);
    let at = rig.headset.next_time();
    let head = turned_left(0.2, 1.6, 0.1, 25.0);
    let second = rig.look(head);
    let third = rig.look(head);
    rig.draw(third.id);
    assert_world(&rig.headset.frame(), &head);
    rig.headset.say(Said::Moved { at, to: None });
    rig.headset.frame();
    let fourth = rig.view();
    assert!(rig.headset.frame().layers.is_empty(), "the picture shown is from before it was heard of");
    let since = rig.view();
    for old in [first, second, third, fourth] {
        rig.draw(old.id);
        assert!(rig.headset.frame().layers.is_empty(), "so is the view it was drawn from: {old:?}");
    }
    rig.draw(since.id);
    assert_world(&rig.headset.frame(), &head);

    // Told of ahead, a view given in between is from before it, too.
    rig.headset.say(Said::Moved { at: openxr::Time::from_nanos(rig.headset.next_time().as_nanos() + 15_000_000), to: None });
    rig.headset.frame();
    rig.headset.frame();
    let between = rig.view();
    rig.draw(between.id);
    assert!(rig.headset.frame().layers.is_empty());
    let since = rig.view();
    rig.draw(since.id);
    assert_world(&rig.headset.frame(), &head);
    rig.end();
}

/// For how long, and what that comes to, is in `pace`'s tests, by a clock of their own.
#[test]
fn a_picture_that_is_done_just_after_it_is_looked_for_is_shown_in_that_frame() {
    let mut rig = Rig::with(|s| (s.period, s.looks) = (50_000_000, false));
    let mut last = rig.look(Posef::IDENTITY).id;
    rig.draw(last);
    rig.headset.frame();
    let mut in_time = 0;
    for _ in 0..20 {
        rig.headset.go();
        // HeadStart looks for a picture as soon as it has told the game of the frame.
        while rig.game.view().is_none_or(|v| v.id == last) {
            std::thread::yield_now();
        }
        last = rig.view().id;
        let slot = rig.game.free();
        rig.game.show(slot, Some(Drawn { id: last, fov: DRAWN_AT, hud: None }));
        rig.headset.handed_in();
        in_time += usize::from(rig.game.held() == rig.game.handle(slot));
        // Whatever became of that one, the next is waited for from here.
        rig.headset.frame();
        last = rig.view().id;
    }
    // A busy PC may be late with some. One look a frame has next to none.
    assert!(in_time >= 10, "{in_time} of 20");
    rig.end();
}

/// The one line of the log that has `what` in it, once the session is over.
fn said_at_the_end(rig: Rig, what: &str) -> String {
    let lines = rig.lines.clone();
    rig.end();
    let lines = lines.lock().unwrap();
    let said: Vec<&String> = lines.iter().filter(|l| l.contains(what)).collect();
    assert_eq!(said.len(), 1, "{lines:?}");
    said[0].clone()
}

const NEW_ONES: &str = "new pictures a second shown in the headset";

/// So many pictures were shown and as many made, but for a few frames as the session begins and ends.
#[track_caller]
fn assert_a_second(said: &str, want: f64) {
    let number = |after: &str| said.split(after).nth(1).unwrap().split([' ', ',']).next().unwrap().parse::<f64>().unwrap();
    for n in [number(" had "), number(" made ")] {
        assert!((n / want - 1.0).abs() < 0.05, "{said}");
    }
}

#[test]
fn a_slow_games_pictures_are_counted_by_the_second_too() {
    let mut rig = Rig::with(|s| s.looks = false);
    // The first picture sets the tally's baseline. Count 30 more over exactly 300 headset frames.
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.headset.frame();
    for _ in 0..30 {
        (0..9).for_each(|_| drop(rig.headset.frame()));
        let view = rig.view();
        rig.draw(view.id);
        rig.headset.frame();
    }
    rig.headset.script(|s| s.should_render = false);
    let said = said_at_the_end(rig, NEW_ONES);
    assert!(said.contains("over 3 s"), "{said}");
    assert_a_second(&said, 10.0);
}

#[test]
fn what_a_game_makes_while_the_headset_takes_no_pictures_is_not_counted() {
    let mut rig = Rig::with(|s| s.looks = false);
    let play = |rig: &mut Rig, frames: usize| {
        for _ in 0..frames {
            let view = rig.view();
            rig.draw(view.id);
            rig.headset.frame();
        }
    };
    rig.look(Posef::IDENTITY);
    for _ in 0..8 {
        play(&mut rig, 20);
        rig.headset.script(|s| s.should_render = false);
        play(&mut rig, 20);
        rig.headset.pass(5 * SECOND);
        rig.headset.script(|s| s.should_render = true);
    }
    play(&mut rig, 20);
    // Nor with the session stopped, and the time that takes is not in it either.
    rig.headset.script(|s| s.by_itself = false);
    rig.hears([S::STOPPING]);
    rig.headset.called("xrEndSession", 1);
    for _ in 0..200 {
        rig.draw_flat();
    }
    rig.headset.pass(100 * SECOND);
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED, S::VISIBLE, S::FOCUSED] {
        rig.headset.say(Said::State(state));
    }
    rig.headset.called("xrBeginSession", 2);
    rig.headset.frame();
    play(&mut rig, 20);
    rig.headset.script(|s| s.by_itself = true);
    let said = said_at_the_end(rig, NEW_ONES);
    assert!(said.contains("over 2 s"), "{said}");
    assert_a_second(&said, 100.0);
}

/// A headset for which every frame that waited is too late.
#[test]
fn a_picture_is_not_waited_for_any_more_where_the_headset_misses_frames_for_it() {
    let mut rig = Rig::with(|s| (s.period, s.late_after, s.looks) = (24_000_000, Some(Duration::from_millis(7)), false));
    // Half as fast as the headset, so that it is waited for in every second frame.
    for _ in 0..200 {
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        rig.headset.frame();
    }
    assert_eq!(rig.said("so none is for 60 s"), 1);
    let said = said_at_the_end(rig, "let go of a frame so long before it was seen");
    assert!(said.matches("21.5 ms").count() == 2, "{said}");
}

#[test]
fn a_game_that_stands_still_does_not_hold_the_headsets_frames_up() {
    let mut rig = Rig::with(|s| s.period = 45_000_000);
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    let took = || {
        let from = Instant::now();
        rig.headset.frame();
        from.elapsed()
    };
    assert!(took() >= Duration::from_millis(15), "its next picture may be about to come");
    let later: Vec<Duration> = (0..8).map(|_| took()).collect();
    assert!(later[3..].iter().min().unwrap() < &Duration::from_millis(15), "{later:?}");
    rig.end();
}

#[test]
fn each_state_of_the_session_is_followed_in_its_order() {
    let mut rig = Rig::with(|s| s.by_itself = false);
    rig.headset.say(Said::State(S::IDLE));
    rig.becomes(State::Resting);
    rig.headset.heard();
    assert!(!rig.headset.calls().contains(&"xrBeginSession"));
    assert_eq!(rig.game.view(), None, "there is nothing to tell yet");

    rig.headset.say(Said::State(S::READY));
    let view = rig.look(Posef::IDENTITY);
    assert_eq!((view.up, view.id, view.size), (false, 0, EYE), "no pose while nobody looks");
    rig.is(State::Resting);
    rig.hears([S::SYNCHRONIZED]);
    assert_eq!(rig.look(Posef::IDENTITY).id, 0);
    rig.is(State::Resting);
    for state in [S::VISIBLE, S::FOCUSED] {
        rig.hears([state]);
        rig.headset.frame();
        rig.is(State::Waiting);
    }
    let view = rig.view();
    assert_ne!(view.id, 0);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    // Taken off, and put on again.
    rig.hears([S::VISIBLE, S::SYNCHRONIZED]);
    rig.headset.frame();
    rig.is(State::Resting);
    rig.hears([S::STOPPING]);
    rig.headset.called("xrEndSession", 1);
    until("the game is told", || rig.game.view().is_some_and(|v| !v.up));
    rig.headset.say(Said::State(S::IDLE));
    rig.headset.say(Said::State(S::READY));
    rig.headset.say(Said::State(S::SYNCHRONIZED));
    rig.headset.say(Said::State(S::VISIBLE));
    rig.headset.called("xrBeginSession", 2);
    rig.headset.frame();
    let id = rig.view().id;
    assert!(rig.view().up && id > view.id);
    rig.draw(id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.script(|s| s.by_itself = true);
    rig.end();
}

#[test]
fn a_headset_taken_off_has_the_game_go_back_to_the_monitor_until_it_is_on_again() {
    let mut rig = Rig::patient(Patience { unseen: Duration::from_millis(300), ..PATIENT }, |s| s.by_itself = false);
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED, S::VISIBLE, S::FOCUSED] {
        rig.headset.say(Said::State(state));
    }
    let view = rig.look(Posef::IDENTITY);
    assert!(view.up);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    // Virtual Desktop's runtime leaves it at this, and never says that the session is stopping.
    rig.hears([S::VISIBLE, S::SYNCHRONIZED]);
    rig.headset.frame();
    rig.is(State::Resting);
    let end = Instant::now() + Duration::from_secs(20);
    while rig.view().up {
        assert!(Instant::now() < end, "the game is not told");
        rig.headset.frame();
    }
    rig.is(State::Resting);
    rig.hears([S::VISIBLE]);
    rig.headset.frame();
    assert!(rig.view().up);
    rig.headset.script(|s| s.by_itself = true);
    rig.end();
}

#[test]
fn the_runtime_is_left_alone_until_a_game_has_a_picture_and_once_none_has() {
    let mut rig = Rig::unpictured(Patience { deserted: Duration::from_millis(300), ..PATIENT }, |_| {});
    rig.headset.run_free();
    std::thread::sleep(LOOK_EVERY * 4);
    rig.is(State::Waiting);
    // Its HeadStart is not the one that is installed now, whose View it saw and could not read.
    rig.game.reads = VIEW_VERSION + 1;
    rig.game.say(1, 0, None, 0);
    until("the other version is said", || matches!(rig.vr.state(), State::OtherVersion(_)));
    rig.game.reads = VIEW_VERSION;
    assert!(rig.headset.calls().is_empty(), "a headset is not taken for a game that has nothing for it");
    rig.draw_flat();
    rig.becomes(State::Flat(rig.pid()));
    until("the game is told where the head is", || rig.game.view().is_some_and(|v| v.up));

    rig.game.show_none();
    rig.headset.called("xrDestroyInstance", 1);
    let calls = rig.headset.calls();
    assert_eq!(calls[calls.len() - 4..], ["xrRequestExitSession", "xrEndSession", "xrDestroySession", "xrDestroyInstance"]);
    rig.becomes(State::Waiting);
    assert!(!rig.view().up);
    rig.draw_flat();
    rig.becomes(State::Flat(rig.pid()));
    rig.end();
}

#[test]
fn states_that_come_out_of_nowhere_are_lived_with() {
    let mut rig = Rig::with(|s| s.by_itself = false);
    for state in [S::STOPPING, S::FOCUSED, S::from_raw(99), S::VISIBLE, S::IDLE] {
        rig.headset.say(Said::State(state));
    }
    rig.becomes(State::Resting);
    rig.headset.heard();
    for state in [S::READY, S::READY, S::FOCUSED, S::READY, S::from_raw(-1), S::VISIBLE] {
        rig.headset.say(Said::State(state));
    }
    rig.headset.say(Said::EventsLost(3));
    let view = rig.look(Posef::IDENTITY);
    assert_ne!(view.id, 0);
    rig.is(State::Waiting);
    assert_eq!(rig.said("dropped 3 events"), 1);
    assert_eq!(rig.said("the session is READY"), 2, "each change is, and a state said twice is none");
    assert_eq!(rig.headset.calls().iter().filter(|c| **c == "xrBeginSession").count(), 1);
    rig.headset.script(|s| s.by_itself = true);
    rig.end();
}

/// Has the session go away by `how`, and come back.
fn lost(how: impl FnOnce(&Runtime), why: &str) {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    how(&rig.headset);
    rig.headset.run_free();
    rig.headset.called("xrDestroyInstance", 1);
    until("it is said how", || rig.said(why) == 1);
    until("the game is told", || rig.game.view().is_some_and(|v| !v.up));
    rig.headset.called("xrBeginSession", 2);
    until("the head is found again", || rig.game.view().is_some_and(|v| v.up && v.id > view.id));
    until("the player is inside again", || {
        let id = rig.game.view().map_or(0, |v| v.id);
        rig.draw(id);
        rig.vr.state() == State::Inside(rig.pid())
    });
    rig.end();
}

#[test]
fn a_session_that_is_lost_is_made_again() {
    let fails = |r: &Runtime| {
        r.script(|s| s.fails.insert("xrEndFrame", Xr::ERROR_SESSION_LOST));
    };
    lost(fails, "xrEndFrame: ERROR_SESSION_LOST");
}

#[test]
fn a_session_about_to_be_lost_is_let_go_of_and_made_again() {
    lost(|r| r.say(Said::State(S::LOSS_PENDING)), "about to be lost");
}

#[test]
fn a_runtime_that_goes_away_is_waited_for() {
    lost(|r| r.say(Said::InstanceLost), "about to go away");
}

#[test]
fn a_player_who_closes_it_in_the_headset_is_left_alone_until_another_game_starts() {
    let mut rig = Rig::new();
    rig.look(Posef::IDENTITY);
    rig.hears([S::STOPPING, S::EXITING]);
    rig.becomes(State::Closed);
    rig.headset.called("xrDestroyInstance", 1);
    rig.vr.games(vec![]);
    std::thread::sleep(LOOK_EVERY * 3);
    rig.is(State::Closed);
    let other = Process::new();
    rig.vr.games(vec![other.id()]);
    rig.headset.called("xrBeginSession", 2);
    rig.headset.frame();
    rig.is(State::Waiting);
    rig.end();
}

#[test]
fn a_pc_with_no_runtime_is_a_state_and_the_runtime_is_found_once_it_is_there() {
    let rig = Rig::with(|s| s.installed = false);
    rig.becomes(State::NoRuntime);
    assert!(rig.headset.calls().is_empty());
    rig.headset.script(|s| s.installed = true);
    rig.headset.frame();
    rig.is(State::Waiting);
    assert_eq!(rig.said("no program is set up"), 1);
    rig.end();
}

#[test]
fn a_runtime_with_no_headset_is_asked_until_there_is_one() {
    let rig = Rig::with(|s| {
        s.headset = false;
        s.layers = vec!["XR_APILAYER_test_one", "XR_APILAYER_test_two"];
    });
    rig.becomes(State::NoHeadset);
    rig.headset.script(|s| s.headset = true);
    rig.headset.frame();
    rig.is(State::Waiting);
    for line in [&format!("the OpenXR runtime is {NAME} 1.2.3"), "layers installed: XR_APILAYER_test_one, XR_APILAYER_test_two", &format!("the headset is {HEADSET}")] {
        assert_eq!(rig.said(line), 1, "{line}: {:#?}", rig.lines.lock().unwrap());
    }
    rig.end();
}

#[test]
fn a_runtime_that_takes_no_direct3d_11_is_said_to() {
    let rig = Rig::with(|s| s.direct3d_11 = false);
    rig.becomes(State::Failed("the OpenXR runtime takes no pictures from Direct3D 11".into()));
    rig.end();
}

#[test]
fn a_runtime_that_does_not_answer_is_not_waited_for() {
    let mut rig = Rig::new();
    rig.look(Posef::IDENTITY);
    rig.headset.script(|s| s.hangs = true);
    let asked = Instant::now();
    rig.vr.stop();
    assert!(!rig.vr.wait(Duration::from_millis(300)));
    assert!(asked.elapsed() < Duration::from_secs(2), "{:?}", asked.elapsed());
    rig.headset.script(|s| s.hangs = false);
    rig.end();
}

#[test]
fn a_runtime_that_stops_answering_with_a_game_on_is_said_to_until_it_is_back() {
    let mut rig = Rig::patient(Patience { answers: Duration::from_millis(500), ..PATIENT }, |_| {});
    rig.headset.run_free();
    let inside = |rig: &mut Rig| {
        until("the player is inside", || {
            let id = rig.game.view().map_or(0, |v| v.id);
            rig.draw(id);
            rig.vr.state() == State::Inside(rig.pid())
        })
    };
    inside(&mut rig);
    rig.headset.script(|s| s.hangs = true);
    rig.becomes(State::NotAnswering);
    rig.headset.script(|s| s.hangs = false);
    inside(&mut rig);
    rig.end();
}

#[test]
fn a_session_is_ended_as_the_runtime_wants_it_or_after_a_second_without() {
    let mut rig = Rig::new();
    rig.look(Posef::IDENTITY);
    let headset = Runtime(rig.headset.0.clone());
    rig.end();
    let calls = headset.calls();
    assert_eq!(calls[calls.len() - 4..], ["xrRequestExitSession", "xrEndSession", "xrDestroySession", "xrDestroyInstance"]);

    let mut rig = Rig::new();
    rig.look(Posef::IDENTITY);
    rig.headset.script(|s| s.by_itself = false);
    let headset = Runtime(rig.headset.0.clone());
    rig.end();
    let calls = headset.calls();
    assert_eq!(calls[calls.len() - 3..], ["xrRequestExitSession", "xrDestroySession", "xrDestroyInstance"]);
}

#[test]
fn a_headset_that_is_not_tracked_gives_no_new_view_and_keeps_the_picture() {
    let mut rig = Rig::with(|s| s.tracking = Tracking::Lost);
    assert_eq!(rig.look(Posef::IDENTITY).id, 0);
    rig.draw_flat();
    assert!(rig.headset.frame().layers.is_empty(), "there is no place for the screen");
    rig.is(State::Untracked);
    rig.headset.script(|s| s.tracking = Tracking::Full);
    let head = turned_left(0.0, 1.6, 0.0, 10.0);
    let view = rig.look(head);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &head);
    let last = rig.view();
    rig.headset.script(|s| s.tracking = Tracking::Lost);
    assert_world(&rig.headset.frame(), &head);
    assert_eq!(rig.view(), last);
    rig.end();
}

#[test]
fn a_centre_is_never_taken_from_a_pose_the_runtime_only_guesses() {
    let mut rig = Rig::with(|s| s.tracking = Tracking::Guessed);
    let made_up = turned_left(0.0, 0.0, 0.0, 180.0);
    assert_eq!(rig.look(made_up).id, 0);
    rig.draw_flat();
    assert!(rig.headset.frame().layers.is_empty(), "there is no place for the screen");
    rig.is(State::Untracked);

    rig.headset.script(|s| s.tracking = Tracking::Full);
    let centre = turned_left(0.2, 1.6, 0.1, 25.0);
    assert!(same(&rig.look(centre).head, &centre));
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);

    for tracking in [Tracking::Guessed, Tracking::Turns] {
        rig.headset.script(|s| s.tracking = tracking);
        let guess = rig.look(made_up);
        assert!(same(&guess.head, &made_up), "{guess:?}");
    }
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    rig.vr.games(vec![process.id()]);
    rig.headset.frame();
    let show = |game: &mut Game| {
        let slot = game.free();
        game.paint(slot, RED, BLUE, GREEN);
        game.show(slot, None);
    };
    show(&mut other);
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.script(|s| s.tracking = Tracking::Full);
    let its_own = turned_left(0.5, 1.4, 0.3, -70.0);
    rig.headset.head(its_own);
    show(&mut other);
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);

    // The runtime moves what everything counts from: the old centre is nowhere now.
    rig.headset.script(|s| s.tracking = Tracking::Guessed);
    rig.headset.frame();
    let last = other.view().unwrap().id;
    rig.headset.say(Said::Moved { at: rig.headset.next_time(), to: Some(turned_left(1.0, 0.0, 0.0, 90.0)) });
    rig.headset.frame();
    let heard_late = other.view().unwrap().id;
    assert!(heard_late <= last + 1);
    rig.headset.frame();
    assert_eq!(other.view().unwrap().id, heard_late);
    rig.headset.script(|s| s.tracking = Tracking::Full);
    rig.headset.frame();
    assert!(same(&other.view().unwrap().head, &its_own));
    rig.end();
}

#[test]
fn putting_on_the_headset_and_regaining_focus_preserve_the_runtime_origin() {
    let mut rig = Rig::with(|s| s.by_itself = false);
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED, S::VISIBLE] {
        rig.headset.say(Said::State(state));
    }
    let desk = turned_left(0.6, 0.7, 0.2, 130.0);
    assert!(same(&rig.look(desk).head, &desk));
    rig.draw_flat();
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    let on = turned_left(0.0, 1.2, 0.0, 10.0);
    assert!(same(&rig.look(on).head, &on), "on the way to the head");
    rig.hears([S::FOCUSED]);
    assert!(same(&rig.look(on).head, &on));
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);

    let turned = turned_left(0.1, 1.2, 0.0, 70.0);
    rig.hears([S::VISIBLE]);
    rig.look(turned);
    rig.hears([S::FOCUSED]);
    assert!(same(&rig.look(turned).head, &turned));
    rig.end();
}

#[test]
fn a_rotation_only_headset_preserves_the_runtime_heading() {
    let mut rig = Rig::with(|s| (s.tracking, s.knows_its_place) = (Tracking::Turns, false));
    let centre = turned_left(0.0, 0.0, 0.0, 40.0);
    assert!(same(&rig.look(centre).head, &centre));
    rig.draw_flat();
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn a_frame_that_will_not_be_seen_has_nothing_in_it() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.script(|s| s.should_render = false);
    rig.draw(view.id);
    for _ in 0..2 {
        assert!(rig.headset.frame().layers.is_empty());
    }
    rig.headset.script(|s| s.should_render = true);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn a_menu_over_everything_is_said_and_the_game_is_there_again_the_moment_it_closes() {
    let mut rig = Rig::patient(Patience { unseen: Duration::from_millis(50), covered: NEVER, away: NEVER, away_most: NEVER, ..PATIENT }, |_| {});
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    assert_eq!(rig.said("the runtime wants pictures"), 1);
    rig.headset.script(|s| s.should_render = false);
    rig.headset.frame();
    std::thread::sleep(Duration::from_millis(60));
    for _ in 0..5 {
        assert!(rig.headset.frame().layers.is_empty());
        rig.is(State::Unseen);
        assert!(!rig.view().up, "the game goes back to the monitor");
    }
    rig.headset.script(|s| s.should_render = true);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::Inside(rig.pid()));
    assert!(rig.view().up);
    for line in ["the runtime wants no pictures", "nothing of HeadStart's is seen"] {
        assert_eq!(rig.said(line), 1, "{line}: {:#?}", rig.lines.lock().unwrap());
    }
    assert!(!rig.headset.calls().contains(&"xrDestroySession"));
    rig.end();
}

#[test]
fn a_headset_that_dropped_its_link_is_looked_for_again_and_the_game_comes_back() {
    let mut rig = Rig::patient(Patience { unseen: Duration::from_millis(100), covered: NEVER, away: NEVER, away_most: NEVER, ..PATIENT }, |_| {});
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.leaves_us();
    rig.headset.script(|s| s.tracking = Tracking::Guessed);
    rig.headset.frame();
    rig.headset.script(|s| (s.tracking, s.headset) = (Tracking::Full, false));
    rig.headset.run_free();
    rig.headset.called("xrDestroyInstance", 1);
    let calls = rig.headset.calls();
    assert_eq!(calls[calls.len() - 4..], ["xrRequestExitSession", "xrEndSession", "xrDestroySession", "xrDestroyInstance"]);
    until("it is said when another is tried", || rig.said("another is tried in 3 s") == 1);
    until("the game is told", || rig.game.view().is_some_and(|v| !v.up));
    rig.becomes(State::NoHeadset);
    rig.headset.script(|s| s.headset = true);
    until("the player is inside again", || {
        let id = rig.game.view().map_or(0, |v| v.id);
        rig.draw(id);
        rig.vr.state() == State::Inside(rig.pid())
    });
    rig.end();
}

#[test]
fn a_player_who_left_in_the_headset_is_brought_back_less_often_each_time() {
    let second = Duration::from_secs(1);
    let rig = Rig::patient(Patience { unseen: Duration::from_millis(50), covered: Duration::from_millis(200), away: second, away_most: 3 * second, ..PATIENT }, |_| {});
    rig.headset.run_free();
    rig.becomes(State::Waiting);
    let sessions = |rig: &Rig| rig.headset.calls().iter().filter(|c| **c == "xrCreateSession").count();
    for (i, wait) in [1, 2, 3, 3].into_iter().enumerate() {
        rig.headset.leaves_us();
        rig.headset.called("xrDestroySession", i + 1);
        until("it is said when another is tried", || rig.lines.lock().unwrap().iter().filter(|l| l.contains("another is tried")).count() == i + 1);
        let last = rig.lines.lock().unwrap().iter().rfind(|l| l.contains("another is tried")).unwrap().clone();
        assert_eq!(last, format!("vr: the session is ended, and another is tried in {wait} s or with the next game"));
        rig.is(State::Unseen);
        assert_eq!(sessions(&rig), i + 1);
        if i == 3 {
            break;
        }
        // The next is not wanted from its start on, so it is never seen for a second.
        rig.headset.leaves_us();
        rig.headset.called("xrBeginSession", i + 2);
    }
    rig.end();
}

#[test]
fn a_player_who_was_back_for_long_is_waited_for_from_the_start_again_and_another_game_brings_them_back() {
    let rig = Rig::patient(Patience { unseen: Duration::from_millis(50), covered: Duration::from_millis(100), away: Duration::from_secs(1), away_most: NEVER, ..PATIENT }, |_| {});
    rig.headset.run_free();
    rig.headset.called("xrBeginSession", 1);
    rig.headset.leaves_us();
    rig.headset.called("xrBeginSession", 2);
    rig.becomes(State::Waiting);
    std::thread::sleep(Duration::from_millis(1200));
    rig.headset.leaves_us();
    until("it is ended again", || rig.said("another is tried in") == 2);
    assert_eq!(rig.said("another is tried in 1 s"), 2, "{:#?}", rig.lines.lock().unwrap());
    rig.end();

    let mut rig = Rig::patient(Patience { unseen: Duration::from_millis(50), covered: Duration::from_millis(100), away: NEVER, away_most: 2 * NEVER, ..PATIENT }, |_| {});
    rig.headset.run_free();
    rig.headset.called("xrBeginSession", 1);
    rig.headset.leaves_us();
    until("it is ended", || rig.said("another is tried in 3600 s or with the next game") == 1);
    let other = Process::new();
    rig.vr.games(vec![rig.pid(), other.id()]);
    rig.headset.called("xrBeginSession", 2);
    until("the game is told where the head is", || rig.game.view().is_some_and(|v| v.up && v.id != 0));
    rig.becomes(State::Waiting);
    rig.headset.leaves_us();
    until("it was not seen for long, and is waited for longer", || rig.said("another is tried in 7200 s") == 1);
    rig.end();
}

#[test]
fn a_session_that_is_not_visible_wants_no_pictures_and_is_left_as_it_is() {
    let covered = Duration::from_millis(500);
    let rig = Rig::patient(Patience { unseen: Duration::ZERO, covered, away: NEVER, away_most: NEVER, ..PATIENT }, |s| (s.by_itself, s.should_render) = (false, false));
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED] {
        rig.headset.say(Said::State(state));
    }
    for _ in 0..5 {
        rig.headset.frame();
        rig.is(State::Resting);
        std::thread::sleep(covered / 4);
    }
    rig.hears([S::VISIBLE]);
    rig.headset.frame();
    rig.is(State::Unseen);
    for state in ["READY", "SYNCHRONIZED", "VISIBLE"] {
        assert_eq!(rig.said(&format!("the session is {state}")), 1);
    }
    // Nor does the time count in which the session does not run.
    rig.hears([S::SYNCHRONIZED, S::STOPPING]);
    rig.headset.called("xrEndSession", 1);
    std::thread::sleep(covered);
    for state in [S::IDLE, S::READY, S::SYNCHRONIZED, S::VISIBLE] {
        rig.headset.say(Said::State(state));
    }
    rig.headset.called("xrBeginSession", 2);
    rig.headset.frame();
    rig.is(State::Unseen);
    rig.headset.script(|s| s.should_render = true);
    rig.headset.frame();
    rig.is(State::Waiting);
    assert!(!rig.headset.calls().contains(&"xrDestroySession"));
    rig.headset.script(|s| s.by_itself = true);
    rig.end();
}

#[test]
fn a_picture_from_a_view_nobody_gave_is_left_out_and_said() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.draw(view.id + 1000);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.pass(2 * SECOND);
    rig.draw(1);
    assert!(rig.headset.frame().layers.is_empty());
    assert!(matches!(rig.vr.state(), State::Failed(why) if why.contains("views HeadStart does not know")));
    // The last 256 are known.
    let old = rig.view().id;
    for _ in 0..254 {
        rig.headset.frame();
    }
    rig.draw(old);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.frame();
    rig.draw(old);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.headset.pass(2 * SECOND);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::Inside(rig.pid()));
    rig.draw(old);
    assert!(rig.headset.frame().layers.is_empty(), "the game goes on, and none of its pictures can be shown");
    rig.end();
}

#[test]
fn a_picture_that_cannot_be_is_refused_by_what_is_wrong_with_it_and_tried_again() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    let good = Drawn { id: view.id, fov: DRAWN_AT, hud: None };
    let refused = |rig: &mut Rig, why: &str| {
        assert!(rig.headset.frame().layers.is_empty(), "{why}");
        assert!(matches!(rig.vr.state(), State::Failed(said) if said.contains(why)), "{why}: {:?}", rig.vr.state());
        rig.headset.pass(SECOND);
        rig.draw(view.id);
        assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    };
    for fov in [Fovf { angle_left: f32::NAN, ..DRAWN_AT[0] }, Fovf { angle_right: -1.1, ..DRAWN_AT[0] }, Fovf { angle_up: 1.6, ..DRAWN_AT[0] }] {
        rig.draw_with(Drawn { fov: [DRAWN_AT[0], fov], ..good });
        refused(&mut rig, "a field of view that cannot be");
    }
    rig.game.say(PICTURE_VERSION, 0x1234_5678, Some(good), 0);
    refused(&mut rig, "opening the game's picture");
    let (_bgra, handle) = shared(&rig.game.device, (EYE.0 * 2, EYE.1), DXGI_FORMAT_B8G8R8A8_UNORM);
    rig.game.say(PICTURE_VERSION, handle, Some(good), 0);
    refused(&mut rig, "is DXGI format 87 with 1 samples");
    let (_small, handle) = shared(&rig.game.device, EYE, windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_R8G8B8A8_UNORM);
    rig.game.say(PICTURE_VERSION, handle, Some(good), 0);
    refused(&mut rig, "is 6x4, and the game says 12x4");
    rig.headset.script(|s| s.fails.insert("xrCreateSwapchain", Xr::ERROR_SIZE_INSUFFICIENT));
    rig.game.resize((9, 9));
    rig.draw(view.id);
    assert!(rig.headset.frame().layers.is_empty());
    assert!(matches!(rig.vr.state(), State::Failed(said) if said.contains("for a picture of 18x9")), "{:?}", rig.vr.state());
    rig.game.resize(EYE);
    rig.headset.pass(SECOND);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.game.resize_both((1, 4));
    rig.draw(view.id);
    assert!(rig.headset.frame().layers.is_empty());
    assert!(matches!(rig.vr.state(), State::Failed(said) if said.contains("is 1x4, too narrow for two eyes")), "{:?}", rig.vr.state());
    rig.game.resize(EYE);
    rig.headset.pass(SECOND);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);

    for version in [PICTURE_VERSION - 1, PICTURE_VERSION + 1] {
        rig.game.say(version, 9, Some(good), 0);
        assert!(rig.headset.frame().layers.is_empty());
        assert!(matches!(rig.vr.state(), State::OtherVersion(said) if said.contains(&format!("version {version} of the layout"))));
    }
    rig.end();
}

/// One that cannot read the View takes VR for down: it shows its flat picture, or none.
#[test]
fn a_game_whose_headstart_reads_another_version_of_the_view_is_said_to_have_another_version() {
    let mut rig = Rig::new();
    for reads in [VIEW_VERSION - 1, VIEW_VERSION + 1] {
        for shows in [true, false] {
            rig.game.reads = VIEW_VERSION;
            let view = rig.look(Posef::IDENTITY);
            rig.draw(view.id);
            assert_world(&rig.headset.frame(), &Posef::IDENTITY);
            rig.is(State::Inside(rig.pid()));
            rig.game.reads = reads;
            let both = if shows { rig.game.handle(0) } else { 0 };
            rig.game.say(1, both, None, 0);
            assert!(rig.headset.frame().layers.is_empty());
            assert!(matches!(rig.vr.state(), State::OtherVersion(said) if said.contains(&format!("version {reads} of the layout"))), "{:?}", rig.vr.state());
        }
    }
    rig.end();
}

#[test]
fn a_block_that_the_game_is_writing_leaves_the_last_picture_up() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.game.begin();
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.game.begin();
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn switching_games_preserves_the_runtime_origin() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.headset.frame();
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    rig.vr.games(vec![process.id(), rig.pid()]);
    let head = turned_left(0.5, 1.0, 0.0, 80.0);
    rig.headset.head(head);
    let show_other = |game: &mut Game| {
        let slot = game.free();
        game.paint(slot, RED, BLUE, GREEN);
        game.show(slot, None);
    };
    show_other(&mut other);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    assert_eq!(other.view(), Some(rig.view()), "both are told where the head is");
    rig.headset.pass(2 * SECOND);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    show_other(&mut other);
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::Flat(process.id()));
    rig.vr.games(vec![process.id()]);
    rig.headset.frame();
    assert!(!rig.view().up, "a game that is not one of them any more is told so");
    assert!(same(&other.view().unwrap().head, &head));
    rig.end();
}

#[test]
fn of_two_games_the_one_in_front_alone_is_told_where_the_head_is_and_shown() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    let show_other = |game: &mut Game| {
        let slot = game.free();
        game.paint(slot, RED, BLUE, GREEN);
        game.show(slot, None);
    };
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(rig.pid());
    // The one behind goes on however long the one in front stands still.
    for _ in 0..3 {
        rig.headset.pass(2 * SECOND);
        show_other(&mut other);
        assert_world(&rig.headset.frame(), &Posef::IDENTITY);
        assert!(rig.view().up && !other.view().is_some_and(|v| v.up));
    }
    rig.vr.front(process.id());
    show_other(&mut other);
    rig.headset.frame();
    show_other(&mut other);
    assert_flat(&rig.headset.frame(), &Posef::IDENTITY);
    rig.is(State::Flat(process.id()));
    assert!(!rig.view().up && other.view().unwrap().up);
    // The player is at their desktop, or in HeadStart.
    rig.vr.front(1);
    rig.headset.frame();
    rig.is(State::Flat(process.id()));
    // It has ended, or is no game of HeadStart's any more.
    rig.vr.games(vec![rig.pid()]);
    rig.headset.frame();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.headset.frame();
    rig.is(State::Inside(rig.pid()));
    rig.end();
}

#[test]
fn a_game_that_was_never_in_front_is_shown_where_it_is_the_only_one() {
    let mut rig = Rig::new();
    // The player's own windows, none of them a game's.
    rig.vr.front(1);
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    // The one in front has ended, and this one was started meanwhile.
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    let slot = other.free();
    other.paint(slot, RED, BLUE, GREEN);
    other.show(slot, None);
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(process.id());
    rig.headset.frame();
    assert!(!rig.view().up);
    rig.vr.games(vec![rig.pid()]);
    rig.headset.frame();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.end();
}

#[test]
fn another_game_takes_over_from_one_in_front_that_hangs_until_that_goes_on() {
    let mut rig = Rig::patient(Patience { between: NEVER, ..PATIENT }, |_| {});
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    let show_other = |game: &mut Game| {
        let slot = game.free();
        game.paint(slot, RED, BLUE, GREEN);
        game.show(slot, None);
    };
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(rig.pid());
    show_other(&mut other);
    rig.headset.pass(19 * SECOND);
    show_other(&mut other);
    rig.headset.frame();
    rig.is(State::Inside(rig.pid()));
    assert!(!other.view().is_some_and(|v| v.up));
    rig.headset.pass(2 * SECOND);
    for _ in 0..4 {
        // The app says at each look which window that is.
        rig.vr.front(rig.pid());
        show_other(&mut other);
        rig.headset.frame();
    }
    rig.is(State::Flat(process.id()));
    assert!(other.view().unwrap().up);
    // It crashes, or takes its picture back.
    rig.game.show_none();
    for _ in 0..4 {
        show_other(&mut other);
        rig.headset.frame();
        rig.is(State::Flat(process.id()));
        assert!(other.view().unwrap().up);
    }
    for _ in 0..4 {
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        show_other(&mut other);
        rig.headset.frame();
    }
    rig.is(State::Inside(rig.pid()));
    assert!(!other.view().unwrap().up);
    rig.end();
}

#[test]
fn a_game_in_front_without_a_picture_leaves_the_headset_to_one_that_has() {
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(process.id());
    for _ in 0..3 {
        let view = rig.look(Posef::IDENTITY);
        assert!(view.up);
        rig.draw(view.id);
        assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    }
    let slot = other.free();
    other.paint(slot, RED, BLUE, GREEN);
    other.show(slot, None);
    rig.headset.frame();
    rig.headset.frame();
    rig.is(State::Flat(process.id()));
    assert!(!rig.view().up);
    rig.end();
}

#[test]
fn a_game_in_front_that_takes_its_picture_back_for_a_moment_keeps_the_headset() {
    for between in [NEVER, Duration::ZERO] {
        let mut rig = Rig::patient(Patience { between, ..PATIENT }, |_| {});
        let process = Process::new();
        let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
        let slot = other.free();
        other.paint(slot, RED, BLUE, GREEN);
        other.show(slot, None);
        rig.vr.games(vec![process.id(), rig.pid()]);
        rig.vr.front(rig.pid());
        rig.draw_flat();
        rig.headset.frame();
        let view = rig.look(Posef::IDENTITY);
        rig.draw(view.id);
        assert_world(&rig.headset.frame(), &Posef::IDENTITY);
        rig.game.show_none();
        for _ in 0..3 {
            rig.headset.frame();
            assert_eq!(other.view().is_some_and(|v| v.up), between.is_zero());
        }
        rig.is(if between.is_zero() { State::Flat(process.id()) } else { State::Waiting });
        for _ in 0..2 {
            let view = rig.look(Posef::IDENTITY);
            rig.draw(view.id);
            rig.headset.frame();
        }
        rig.is(State::Inside(rig.pid()));
        assert!(!other.view().is_some_and(|v| v.up));
        rig.end();
    }
}

#[test]
fn a_game_that_stands_still_does_not_take_the_place_of_one_that_hangs() {
    let mut rig = Rig::new();
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    let slot = other.free();
    other.paint(slot, RED, BLUE, GREEN);
    other.show(slot, None);
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    assert_world(&rig.headset.frame(), &Posef::IDENTITY);
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(rig.pid());
    rig.headset.frame();
    rig.headset.pass(21 * SECOND);
    for _ in 0..4 {
        rig.headset.frame();
        rig.is(State::Inside(rig.pid()));
    }
    rig.end();
}

#[test]
fn a_player_who_closed_it_in_the_headset_may_go_from_one_game_to_another() {
    let mut rig = Rig::new();
    let process = Process::new();
    let mut other = Game::new(process.id(), software_card(), EYE, PANEL);
    let slot = other.free();
    other.paint(slot, RED, BLUE, GREEN);
    other.show(slot, None);
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.vr.games(vec![process.id(), rig.pid()]);
    rig.vr.front(rig.pid());
    rig.headset.frame();
    rig.hears([S::STOPPING, S::EXITING]);
    rig.becomes(State::Closed);
    rig.headset.called("xrDestroyInstance", 1);
    std::thread::sleep(LOOK_EVERY * 3);
    rig.vr.front(process.id());
    std::thread::sleep(LOOK_EVERY * 3);
    rig.is(State::Closed);
    rig.vr.games(vec![process.id()]);
    std::thread::sleep(LOOK_EVERY * 3);
    rig.is(State::Closed);
    rig.end();
}

#[test]
fn the_picture_being_read_is_not_drawn_over_however_quick_the_game_is() {
    const WHITE: [u8; 4] = [255; 4];
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.headset.script(|s| s.stops = true);
    rig.headset.go();
    rig.headset.stopped();
    for _ in 0..7 {
        let slot = rig.game.free();
        rig.game.paint(slot, WHITE, WHITE, WHITE);
        rig.game.show(slot, Some(Drawn { id: view.id, fov: DRAWN_AT, hud: None }));
    }
    rig.headset.script(|s| s.stops = false);
    assert_world(&rig.headset.handed_in(), &Posef::IDENTITY);
    rig.end();
}

/// Copies are only given to the graphics card, which does them when it comes to them.
#[test]
fn a_picture_is_held_until_the_graphics_card_has_copied_it() {
    const BIG: (u32, u32) = (4096, 4096);
    let mut rig = Rig::new();
    let view = rig.look(Posef::IDENTITY);
    rig.draw(view.id);
    rig.headset.frame();
    rig.headset.script(|s| s.looks = false);
    let device = rig.headset.device();
    let context = unsafe { device.GetImmediateContext() }.unwrap();
    let [(from, _), (to, _)] = [0, 1].map(|_| shared(&device, BIG, DXGI_FORMAT_B8G8R8A8_UNORM));
    for _ in 0..100 {
        unsafe { context.CopyResource(&to, &from) };
    }
    rig.draw(view.id);
    rig.headset.frame();
    let being_copied = rig.game.held();
    rig.draw(view.id);
    rig.headset.frame();
    assert_eq!(rig.game.held(), being_copied, "the graphics card is still busy with what comes before the copy");
    until("the newest is taken", || {
        rig.headset.frame();
        rig.game.held() != being_copied
    });
    rig.end();
}

#[test]
fn a_picture_counts_as_held_only_once_it_is_still_the_newest_after() {
    use std::cell::RefCell;
    let picture = |handle| share::Shared { both: crate::picture::Picture { handle, width: 12, height: 4, frames: handle * 10 }, follows: true, world: None };
    let run = |newest: u64, then: Vec<Option<u64>>| {
        let (holds, mut then) = (RefCell::new(Vec::new()), then.into_iter());
        let held = session::held(picture(newest), |h| holds.borrow_mut().push(h), || then.next().expect("no more is read").map(picture));
        (held.map(|p| p.both.handle), holds.into_inner())
    };
    assert_eq!(run(1, vec![Some(1)]), (Some(1), vec![1]));
    assert_eq!(run(1, vec![Some(2), Some(3), Some(3)]), (Some(3), vec![1, 2, 3]));
    assert_eq!(run(1, vec![Some(2), None]), (None, vec![1, 2]));
    let (held, holds) = run(1, (2..20).map(Some).collect());
    assert_eq!((held, holds.len()), (None, 8), "it is left for the next frame");
}

/// The textures opened are kept by their handles, which would show an old one if a handle came to
/// mean another while the first is open.
#[test]
fn the_handle_of_a_texture_that_is_open_here_is_not_given_to_another() {
    let (game, headset) = (software_card(), software_card());
    let (texture, handle) = shared(&game, (64, 64), DXGI_FORMAT_B8G8R8A8_UNORM);
    let mut open: Option<windows::Win32::Graphics::Direct3D11::ID3D11Texture2D> = None;
    let there = |handle: u64, into: &mut _| unsafe { headset.OpenSharedResource(windows::Win32::Foundation::HANDLE(handle as usize as *mut _), into) };
    there(handle, &mut open).unwrap();
    drop(texture);
    let flushed = |device: &ID3D11Device| unsafe {
        let context = device.GetImmediateContext().unwrap();
        context.ClearState();
        context.Flush();
    };
    flushed(&game);
    let later: Vec<_> = (0..200).map(|_| shared(&game, (64, 64), DXGI_FORMAT_B8G8R8A8_UNORM)).collect();
    assert!(later.iter().all(|(_, h)| *h != handle));
}

/// A PC may have no Visual C++ runtime, and HeadStart has to start there. This test is linked as
/// headstart.exe is, with OpenXR's loader in it.
#[test]
fn the_loader_brings_no_dll_of_visual_c_with_it() {
    assert_ne!(installed as fn() -> openxr::Result<Entry> as usize, 0);
    let exe = std::fs::read(std::env::current_exe().unwrap()).unwrap().to_ascii_lowercase();
    // Backwards, so that these are not themselves what is found.
    let has = |backwards: &str| {
        let name: Vec<u8> = backwards.bytes().rev().collect();
        exe.windows(name.len()).any(|w| w == name)
    };
    assert!(has("lld.11d3d"), "it finds the names of DLLs");
    for name in ["lld.041emitnurcv", "lld.1_041emitnurcv", "lld.041pcvsm", "lld.d041pcvsm", "lld.041trcnoc"] {
        assert!(!has(name), "{name}");
    }
}
