// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! How busy a game and what HeadStart does for it keep the graphics card, from the counters Windows keeps for every maker's.

use std::collections::BTreeMap;
use std::ffi::c_void;
use std::ptr::{null, null_mut};
use std::sync::{Arc, Mutex, Weak};
use std::time::{Duration, Instant};

use openxr::sys::platform::LUID;
use windows_sys::Win32::System::Performance::{
    PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW, PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE_ITEM_W, PDH_FMT_DOUBLE, PDH_MORE_DATA,
};
use windows_sys::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_BELOW_NORMAL};

const EVERY: Duration = Duration::from_secs(1);
/// Windows has no valid answer now and then, as when a process ends in the middle of a reading. After so many without one in a
/// row the counters are opened anew, so long after that.
const MISSES: u32 = 10;
const PAUSE: Duration = Duration::from_secs(60);
/// Windows has these names in the player's language too. This is the English one, and is asked for as such.
const COUNTER: &str = "\\GPU Engine(*)\\Utilization Percentage";

/// One engine of a card, and how much of the last second a process had it work, in percent.
pub type Reading = (String, f64);

/// Reads every process's engines.
pub trait Counters {
    fn read(&mut self) -> Result<Vec<Reading>, String>;
}

pub type Open = fn() -> Result<Box<dyn Counters>, String>;

/// Windows' own.
pub fn windows() -> Result<Box<dyn Counters>, String> {
    Ok(Box::new(Pdh::open()?))
}

/// How much of the time `pid` keeps the busiest of the engines that draw at work, of the card `luid` names, with what `ours` has
/// that engine do for its pictures. None where Windows says nothing of `pid` there.
pub fn load(readings: &[Reading], pid: u32, ours: u32, luid: (u32, u32)) -> Option<f64> {
    let game = engines(readings, pid, luid);
    let ours = engines(readings, ours, luid);
    game.into_iter().map(|(engine, busy)| busy + ours.get(&engine).unwrap_or(&0.0)).reduce(f64::max).map(|busy| busy.min(1.0))
}

fn engines(readings: &[Reading], pid: u32, luid: (u32, u32)) -> BTreeMap<String, f64> {
    // As in pid_4242_luid_0x00000000_0x0001D022_phys_0_eng_0_engtype_3D.
    let whose = format!("pid_{pid}_luid_0x{:08x}_0x{:08x}_", luid.1, luid.0);
    let mut engines: BTreeMap<String, f64> = BTreeMap::new();
    for (name, percent) in readings {
        let name = name.to_ascii_lowercase();
        let Some(engine) = name.strip_prefix(&whose) else { continue };
        if engine.split_once("engtype_").is_some_and(|(_, kind)| kind.contains("3d") || kind.contains("compute")) {
            *engines.entry(engine.to_string()).or_default() += percent / 100.0;
        }
    }
    engines
}

#[derive(Default)]
struct Asked {
    pid: Option<u32>,
    /// Counts the readings of that game, and the last of them.
    read: u64,
    last: Option<f64>,
    failed: Option<String>,
}

/// Reads the counters once a second on a thread of its own, as that can take milliseconds, for as long as this is there.
pub struct Card {
    asked: Arc<Mutex<Asked>>,
    /// What [`Card::of`] answered last.
    said: (u32, u64, Option<f64>),
}

impl Card {
    pub fn watch(luid: LUID, open: Open) -> std::io::Result<Card> {
        let asked = Arc::new(Mutex::new(Asked::default()));
        let weak = Arc::downgrade(&asked);
        std::thread::Builder::new().name("vr-card".into()).spawn(move || {
            // SAFETY: this thread's own handle.
            unsafe { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) };
            watch(&weak, (luid.LowPart, luid.HighPart as u32), open, PAUSE);
        })?;
        Ok(Card { asked, said: (0, 0, None) })
    }

    /// How often `pid` has been read since it was asked for, and what the last said.
    pub fn of(&mut self, pid: u32) -> (u64, Option<f64>) {
        if self.said.0 != pid {
            self.said = (pid, 0, None);
        }
        // Never waited for: the thread that has it may be kept off the processor by the game, and this one draws the headset's
        // frames.
        if let Ok(mut asked) = self.asked.try_lock() {
            if asked.pid != Some(pid) {
                *asked = Asked { pid: Some(pid), failed: asked.failed.take(), ..Asked::default() };
            }
            self.said = (pid, asked.read, asked.last);
        }
        (self.said.1, self.said.2)
    }

    /// Why there are no readings, once.
    pub fn failed(&self) -> Option<String> {
        self.asked.try_lock().ok()?.failed.take()
    }
}

fn watch(asked: &Weak<Mutex<Asked>>, luid: (u32, u32), open: Open, pause: Duration) {
    let mut said = false;
    while let Err(why) = read(asked, luid, open) {
        let since = Instant::now();
        while since.elapsed() < pause {
            let Some(asked) = asked.upgrade() else { return };
            if !std::mem::replace(&mut said, true) {
                asked.lock().unwrap().failed = Some(why.clone());
            }
            drop(asked);
            std::thread::sleep(EVERY.min(pause));
        }
    }
}

/// Until nobody asks any more, or there are no readings.
fn read(asked: &Weak<Mutex<Asked>>, luid: (u32, u32), open: Open) -> Result<(), String> {
    let mut counters = open()?;
    let mut misses = 0;
    loop {
        std::thread::sleep(EVERY);
        let Some(asked) = asked.upgrade() else { return Ok(()) };
        let Some(pid) = asked.lock().unwrap().pid else { continue };
        let last = match counters.read() {
            Ok(readings) => load(&readings, pid, std::process::id(), luid),
            Err(why) if misses == MISSES => return Err(why),
            Err(_) => {
                misses += 1;
                continue;
            }
        };
        misses = 0;
        let mut asked = asked.lock().unwrap();
        if asked.pid == Some(pid) {
            (asked.read, asked.last) = (asked.read + 1, last);
        }
    }
}

struct Pdh {
    query: *mut c_void,
    counter: *mut c_void,
    room: Vec<PDH_FMT_COUNTERVALUE_ITEM_W>,
    first: bool,
}

impl Pdh {
    fn open() -> Result<Pdh, String> {
        let mut pdh = Pdh { query: null_mut(), counter: null_mut(), room: Vec::new(), first: true };
        let path: Vec<u16> = COUNTER.encode_utf16().chain([0]).collect();
        // SAFETY: places for the answers, and a NUL-terminated path.
        unsafe {
            said("PdhOpenQueryW", PdhOpenQueryW(null(), 0, &mut pdh.query))?;
            said("PdhAddEnglishCounterW", PdhAddEnglishCounterW(pdh.query, path.as_ptr(), 0, &mut pdh.counter))?;
        }
        Ok(pdh)
    }
}

fn said(what: &str, answer: u32) -> Result<(), String> {
    if answer == 0 { Ok(()) } else { Err(format!("{what} answers {answer:#x}")) }
}

impl Counters for Pdh {
    fn read(&mut self) -> Result<Vec<Reading>, String> {
        // SAFETY: open for as long as self.
        said("PdhCollectQueryData", unsafe { PdhCollectQueryData(self.query) })?;
        if std::mem::take(&mut self.first) {
            return Ok(Vec::new());
        }
        loop {
            let (mut bytes, mut items) = ((self.room.len() * size_of::<PDH_FMT_COUNTERVALUE_ITEM_W>()) as u32, 0);
            let room = if self.room.is_empty() { null_mut() } else { self.room.as_mut_ptr() };
            // SAFETY: as many bytes as the room has. The names in it lie behind the items.
            match unsafe { PdhGetFormattedCounterArrayW(self.counter, PDH_FMT_DOUBLE, &mut bytes, &mut items, room) } {
                PDH_MORE_DATA => {
                    // SAFETY: of numbers and pointers, for which zeros are fine.
                    let none = || unsafe { std::mem::zeroed() };
                    // What is said to be needed holds only where nothing was given.
                    let room = ((bytes as usize).div_ceil(size_of::<PDH_FMT_COUNTERVALUE_ITEM_W>()) + 64).max(self.room.len() * 2);
                    self.room.resize_with(room, none);
                }
                0 => {
                    let valid = |i: &&PDH_FMT_COUNTERVALUE_ITEM_W| [PDH_CSTATUS_VALID_DATA, PDH_CSTATUS_NEW_DATA].contains(&i.FmtValue.CStatus);
                    // SAFETY: each name ends in a NUL within the room, and the value is a double as was asked.
                    let one = |i: &PDH_FMT_COUNTERVALUE_ITEM_W| unsafe {
                        let long = (0..).take_while(|&n| *i.szName.add(n) != 0).count();
                        (String::from_utf16_lossy(std::slice::from_raw_parts(i.szName, long)), i.FmtValue.Anonymous.doubleValue)
                    };
                    return Ok(self.room[..items as usize].iter().filter(valid).map(one).collect());
                }
                e => return said("PdhGetFormattedCounterArrayW", e).map(|()| Vec::new()),
            }
        }
    }
}

impl Drop for Pdh {
    fn drop(&mut self) {
        if !self.query.is_null() {
            // SAFETY: open, and only this has it.
            unsafe { PdhCloseQuery(self.query) };
        }
    }
}

#[cfg(test)]
mod tests {
    use std::sync::atomic::{AtomicU32, Ordering};

    use super::*;

    const ONE: (u32, u32) = (0x1d022, 0);
    const TWO: (u32, u32) = (0x20977, 0);

    fn readings(of: &[(u32, (u32, u32), &str, f64)]) -> Vec<Reading> {
        of.iter().map(|(pid, luid, engine, percent)| (format!("pid_{pid}_luid_0x{:08X}_0x{:08X}_phys_0_eng_{engine}", luid.1, luid.0), *percent)).collect()
    }

    #[test]
    fn a_games_own_load_is_of_its_busiest_engine_that_draws_on_the_headsets_card() {
        let all = readings(&[
            (42, ONE, "0_engtype_3D", 61.0),
            (42, ONE, "1_engtype_Compute_0", 20.0),
            (42, ONE, "5_engtype_VideoEncode", 95.0),
            (42, ONE, "4_engtype_Copy", 90.0),
            (42, TWO, "0_engtype_3D", 88.0),
            // Another program's, and one whose number begins the same.
            (7, ONE, "0_engtype_3D", 39.0),
            (421, ONE, "0_engtype_3D", 77.0),
            // HeadStart's own, which counts where the game is.
            (8, ONE, "0_engtype_3D", 4.0),
            (8, ONE, "2_engtype_3D", 70.0),
        ]);
        assert_eq!(load(&all, 42, 9, ONE), Some(0.61));
        assert_eq!(load(&all, 42, 9, TWO), Some(0.88));
        assert_eq!(load(&all, 7, 9, ONE), Some(0.39));
        assert_eq!(load(&all, 42, 8, ONE), Some(0.65));
        assert_eq!(load(&all, 43, 8, ONE), None);
        assert_eq!(load(&readings(&[(42, ONE, "5_engtype_VideoEncode", 95.0)]), 42, 9, ONE), None);
        assert_eq!(load(&readings(&[(42, ONE, "0_engtype_High Priority 3D", 130.0)]), 42, 9, ONE), Some(1.0));
    }

    struct Made(Vec<Reading>);

    impl Counters for Made {
        fn read(&mut self) -> Result<Vec<Reading>, String> {
            Ok(self.0.clone())
        }
    }

    fn until(what: &str, mut done: impl FnMut() -> bool) {
        let end = Instant::now() + Duration::from_secs(20);
        while !done() {
            assert!(Instant::now() < end, "waited in vain until {what}");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    #[test]
    fn a_pc_without_the_counters_says_so_once_and_has_no_readings() {
        let mut card = Card::watch(LUID { LowPart: ONE.0, HighPart: 0 }, || Err("no such counter".into())).unwrap();
        let mut why = None;
        until("it is said", || {
            assert_eq!(card.of(42), (0, None));
            why = card.failed();
            why.is_some()
        });
        assert_eq!((why.as_deref(), card.failed()), (Some("no such counter"), None));
    }

    #[test]
    fn a_reading_that_fails_now_and_then_is_left_out_and_the_next_one_counts() {
        struct Fails(u32);
        impl Counters for Fails {
            fn read(&mut self) -> Result<Vec<Reading>, String> {
                self.0 += 1;
                if self.0 % 3 == 1 { Err("no valid data".into()) } else { Ok(readings(&[(42, ONE, "0_engtype_3D", 61.0)])) }
            }
        }
        let mut card = Card::watch(LUID { LowPart: ONE.0, HighPart: 0 }, || Ok(Box::new(Fails(0)))).unwrap();
        until("it is read twice after it failed twice", || card.of(42).0 >= 3);
        assert_eq!((card.of(42).1, card.failed()), (Some(0.61), None));
    }

    #[test]
    fn counters_that_stop_are_opened_anew_and_that_is_said_once() {
        static OPENED: AtomicU32 = AtomicU32::new(0);
        struct Stops;
        impl Counters for Stops {
            fn read(&mut self) -> Result<Vec<Reading>, String> {
                Err("gone".into())
            }
        }
        let open: Open = || match OPENED.fetch_add(1, Ordering::Relaxed) {
            0 => Ok(Box::new(Stops)),
            1 => Err("still gone".into()),
            _ => Ok(Box::new(Made(readings(&[(42, ONE, "0_engtype_3D", 61.0)])))),
        };
        let asked = Arc::new(Mutex::new(Asked { pid: Some(42), ..Asked::default() }));
        let weak = Arc::downgrade(&asked);
        let thread = std::thread::spawn(move || watch(&weak, ONE, open, Duration::from_millis(10)));
        until("it is read again", || asked.lock().unwrap().read > 0);
        let mut now = asked.lock().unwrap();
        assert_eq!((now.last, now.failed.take().as_deref()), (Some(0.61), Some("gone")));
        drop(now);
        drop(asked);
        thread.join().unwrap();
    }

    #[test]
    fn a_reader_in_the_middle_of_its_answer_is_not_waited_for() {
        let mut card = Card::watch(LUID { LowPart: ONE.0, HighPart: 0 }, || Ok(Box::new(Made(readings(&[(42, ONE, "0_engtype_3D", 61.0)]))))).unwrap();
        until("it is read", || card.of(42).0 > 0);
        let asked = card.asked.clone();
        let _held = asked.lock().unwrap();
        assert_eq!((card.of(42).1, card.of(7), card.failed()), (Some(0.61), (0, None), None));
    }

    #[test]
    fn another_game_is_read_from_the_start() {
        let made = || Ok(Box::new(Made(readings(&[(42, ONE, "0_engtype_3D", 61.0), (7, ONE, "0_engtype_3D", 39.0)]))) as Box<dyn Counters>);
        let mut card = Card::watch(LUID { LowPart: ONE.0, HighPart: 0 }, made).unwrap();
        until("the first is read", || card.of(42).0 > 0);
        assert_eq!(card.of(42).1, Some(0.61));
        assert_eq!(card.of(7), (0, None));
        until("the other is read", || card.of(7).0 > 0);
        assert_eq!(card.of(7).1, Some(0.39));
    }

    /// Whatever card and language this PC has. One with no graphics card at all has no such counter.
    #[test]
    fn windows_has_the_counter_by_its_english_name_or_says_that_it_has_not() {
        match Pdh::open() {
            Ok(mut pdh) => {
                assert!(pdh.read().unwrap().is_empty());
                std::thread::sleep(Duration::from_millis(100));
                if let Ok(all) = pdh.read() {
                    assert!(all.iter().all(|(name, _)| name.starts_with("pid_")), "{all:?}");
                }
            }
            Err(why) => assert!(why.starts_with("PdhAddEnglishCounterW"), "{why}"),
        }
    }
}
