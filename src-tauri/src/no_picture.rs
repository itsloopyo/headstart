// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the player reads in the headset while VR is on and a game draws with what VR does not work
//! with. Without that they would see whatever their headset's software makes of the game's window,
//! which for a game on Vulkan can be nothing but the pointer. Nothing is said of any other game
//! without a picture, as it may only be starting.

use std::collections::BTreeMap;

use headstart_core::msg;

use crate::games::Read;
use crate::language;

/// What there is to say of each game HeadStart has had on, None where 3D is on or off for another
/// reason. It is kept until the process has ended, whether HeadStart lists the game or not.
#[derive(Default)]
pub struct NoPicture(BTreeMap<u32, Option<String>>);

impl NoPicture {
    /// One look at `games`. `read` is asked of each until its backend has said how it is with 3D.
    pub fn step(&mut self, games: &[u32], ended: impl Fn(u32) -> bool, mut read: impl FnMut(u32) -> Option<Read>) -> BTreeMap<u32, String> {
        self.0.retain(|pid, _| !ended(*pid));
        for &pid in games {
            if self.0.contains_key(&pid) {
                continue;
            }
            let Some(Read { status: Some(status), play_picks_renderer, .. }) = read(pid) else { continue };
            let Some(stereo) = status.features.into_iter().find(|f| f.name == "stereo") else { continue };
            let said = stereo.renderer.map(|renderer| {
                language::say(&if play_picks_renderer { msg!("game.renderer.unsupported", renderer = renderer) } else { msg!("game.renderer.unusable", renderer = renderer) })
            });
            self.0.insert(pid, said);
        }
        games.iter().filter_map(|pid| Some((*pid, self.0.get(pid)?.clone()?))).collect()
    }

    /// Whether the process `pid` is still the one that was looked at.
    pub fn knows(&self, pid: u32) -> bool {
        self.0.contains_key(&pid)
    }

    #[cfg(test)]
    pub fn of(pid: u32, said: &str) -> NoPicture {
        NoPicture([(pid, Some(said.to_string()))].into())
    }
}

#[cfg(test)]
mod tests {
    use headstart_core::backend::{Feature, Status};

    use super::*;

    fn stereo(off: Option<&str>, renderer: Option<&str>, play_picks_renderer: bool) -> Option<Read> {
        let mut status = Status::default();
        status.features.push(Feature { name: "stereo".into(), off: off.map(Into::into), why: None, renderer: renderer.map(Into::into), failed: false });
        Some(Read::of(status, play_picks_renderer))
    }

    const VULKAN: &str = "the game draws with Vulkan, and 3D needs Direct3D 9, 11 or 12";

    #[test]
    fn the_headset_says_only_of_a_game_on_the_wrong_renderer_that_it_has_no_picture() {
        let mut said = NoPicture::default();
        let one = said.step(&[5, 6], |_| false, |pid| stereo(Some(VULKAN), Some("Vulkan"), pid == 5));
        assert!(one[&5].contains("Vulkan") && one[&5].contains("Play") && !one[&5].contains('{'), "{one:?}");
        assert!(one[&6].contains("Vulkan") && !one[&6].contains("Play"), "Play starts this one no other way: {one:?}");
        assert_eq!(said.step(&[5, 6], |_| false, |_| panic!("it is known")), one);

        // Starting, with a backend that has not said, with 3D on, and off for another reason.
        assert!(said.step(&[7], |_| false, |_| None).is_empty());
        assert!(said.step(&[7], |_| false, |_| Some(Read::of(Status::default(), false))).is_empty());
        assert!(said.step(&[7, 8], |_| false, |pid| if pid == 7 { stereo(None, None, false) } else { stereo(Some("a step of the frame threw"), None, false) }).is_empty());
    }

    #[test]
    fn a_game_is_known_until_its_process_has_ended() {
        let mut said = NoPicture::default();
        let vulkan = |_| stereo(Some(VULKAN), Some("Vulkan"), true);
        said.step(&[5], |_| false, vulkan);
        assert!(said.step(&[], |_| false, vulkan).is_empty());
        assert!(said.knows(5), "it may only have no window for a while");
        said.step(&[], |pid| pid == 5, vulkan);
        assert!(!said.knows(5));
    }
}
