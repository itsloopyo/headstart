// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the player reads in the headset while VR is on and a game has no picture for it. Without
//! that they would see whatever their headset's software makes of the game's window, which for a
//! game on Vulkan can be nothing but the pointer.

use std::collections::BTreeMap;
use std::time::{Duration, Instant};

use headstart_core::backend::Status;
use headstart_core::msg;

use crate::language;

/// A game that has not said why has had no picture for this long. It may still be starting before that.
const STARTING: Duration = Duration::from_secs(30);

/// What there is to say of each game HeadStart has on, once that is known.
#[derive(Default)]
pub struct NoPicture(BTreeMap<u32, (Instant, Option<String>)>);

impl NoPicture {
    /// One look at `games`. The headset itself leaves out what is said of a game that has had a picture.
    pub fn step(&mut self, games: &[u32], now: Instant, mut status: impl FnMut(u32) -> Option<Status>) -> BTreeMap<u32, String> {
        self.0.retain(|pid, _| games.contains(pid));
        for &pid in games {
            let (since, said) = self.0.entry(pid).or_insert((now, None));
            if said.is_some() {
                continue;
            }
            let stereo = status(pid).and_then(|s| s.features.into_iter().find(|f| f.name == "stereo" && f.off.is_some()));
            let none = msg!("headset.no_picture");
            let what = match stereo {
                Some(f) => f.renderer.map_or(none, |renderer| msg!("game.renderer.unsupported", renderer = renderer)),
                None if now.duration_since(*since) >= STARTING => none,
                None => continue,
            };
            *said = Some(language::say(&what));
        }
        self.0.iter().filter_map(|(pid, (_, said))| Some((*pid, said.clone()?))).collect()
    }
}

#[cfg(test)]
impl NoPicture {
    pub fn is_new(&self) -> bool {
        self.0.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use headstart_core::backend::Feature;

    use super::*;

    fn stereo(off: Option<&str>, renderer: Option<&str>) -> Option<Status> {
        let feature = Feature { name: "stereo".into(), off: off.map(Into::into), renderer: renderer.map(Into::into), failed: false };
        let mut status = Status::default();
        status.features.push(feature);
        Some(status)
    }

    #[test]
    fn the_headset_says_why_a_game_has_no_picture_or_after_a_while_that_it_has_none() {
        let (mut said, start) = (NoPicture::default(), Instant::now());
        let at = |s: u64| start + Duration::from_secs(s);
        let vulkan = |_| stereo(Some("the game draws with Vulkan, and 3D needs Direct3D 9, 11 or 12"), Some("Vulkan"));
        let one = said.step(&[5], at(0), vulkan);
        assert!(one[&5].contains("Vulkan") && !one[&5].contains('{'), "{one:?}");
        assert_eq!(said.step(&[5], at(1), |_| panic!("it is known")), one);

        let other = said.step(&[6], at(2), |_| stereo(Some("a step of the frame threw"), None));
        assert_eq!(other.keys().collect::<Vec<_>>(), [&6], "the other game is gone");
        assert!(!other[&6].contains("Vulkan"));

        assert!(said.step(&[7], at(10), |_| None).is_empty());
        assert!(said.step(&[7], at(39), |_| stereo(None, None)).is_empty(), "it may be starting");
        assert_eq!(said.step(&[7], at(40), |_| stereo(None, None))[&7], other[&6]);
    }
}
