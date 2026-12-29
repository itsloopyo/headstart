// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the player reads in the headset while VR is on and a game draws with what VR does not work
//! with, is on someone else's server, where VR stays off, or has its HDR on. Without that they would see whatever
//! their headset's software makes of the game's window, which for a game on Vulkan can be nothing but
//! the pointer. Nothing is said of any other game without a picture, as it may only be starting.

use std::collections::BTreeMap;

use headstart_core::backend::Why;
use headstart_core::locale::{self, Language, Msg};
use headstart_core::msg;

use crate::games::Read;
use crate::language;

/// What there is to say of each game HeadStart has had on, None where 3D is on or off for another
/// reason. It is known until the process has ended, whether HeadStart lists the game or not.
#[derive(Default)]
pub struct NoPicture(BTreeMap<u32, Said>);

enum Said {
    /// What the game draws with stays as it is.
    ForGood(String),
    /// The player can join a server and leave it.
    ForNow(Option<String>),
}

impl Said {
    fn text(&self) -> Option<&String> {
        match self {
            Said::ForGood(text) => Some(text),
            Said::ForNow(text) => text.as_ref(),
        }
    }
}

/// In the language Headstart is shown in, with the English below safety text that nobody has checked.
fn read_there(msg: &Msg, lang: &Language) -> String {
    let said = msg.said(lang);
    if msg.unreviewed(lang) {
        format!("{said}\n\n{}", msg.said(locale::english()))
    } else {
        said
    }
}

impl NoPicture {
    /// One look at `games`. `read` is asked of each, except where its answer cannot change any more.
    pub fn step(&mut self, games: &[u32], ended: impl Fn(u32) -> bool, mut read: impl FnMut(u32) -> Option<Read>) -> BTreeMap<u32, String> {
        self.0.retain(|pid, _| !ended(*pid));
        for &pid in games {
            if matches!(self.0.get(&pid), Some(Said::ForGood(_))) {
                continue;
            }
            let Some(Read { status: Some(status), play_picks_renderer, .. }) = read(pid) else { continue };
            let Some(stereo) = status.features.into_iter().find(|f| f.name == "stereo") else { continue };
            let said = match stereo.renderer {
                Some(renderer) => {
                    Said::ForGood(language::say(&if play_picks_renderer { msg!("game.renderer.unsupported", renderer = renderer) } else { msg!("game.renderer.unusable", renderer = renderer) }))
                }
                None => Said::ForNow(match stereo.why {
                    Some(Why::OthersServer) => Some(read_there(&msg!("status.why.others_server"), language::shown())),
                    Some(Why::Hdr) => Some(language::say(&msg!("status.why.hdr"))),
                    _ => None,
                }),
            };
            self.0.insert(pid, said);
        }
        games.iter().filter_map(|pid| Some((*pid, self.0.get(pid)?.text()?.clone()))).collect()
    }

    /// Whether the process `pid` is still the one that was looked at.
    pub fn knows(&self, pid: u32) -> bool {
        self.0.contains_key(&pid)
    }

    #[cfg(test)]
    pub fn of(pid: u32, said: &str) -> NoPicture {
        NoPicture([(pid, Said::ForGood(said.to_string()))].into())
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
    fn the_headset_says_that_vr_is_off_on_someone_elses_server_for_as_long_as_the_player_is_there() {
        let server = || {
            let mut status = Status::default();
            status.features.push(Feature { name: "stereo".into(), off: Some("the game is on a server that is not its own".into()), why: Some(Why::OthersServer), renderer: None, failed: false });
            Some(Read::of(status, false))
        };
        let mut said = NoPicture::default();
        assert!(said.step(&[5], |_| false, |_| stereo(None, None, false)).is_empty());
        let there = said.step(&[5], |_| false, |_| server());
        assert!(there[&5].contains("someone else's server"), "{there:?}");
        assert_eq!(said.step(&[5], |_| false, |_| None), there, "the log could not be read this time");
        assert!(said.step(&[5], |_| false, |_| stereo(None, None, false)).is_empty());
        assert!(said.knows(5), "so that it is not said once more on the next server");
    }

    #[test]
    fn the_headset_says_that_the_games_hdr_has_to_be_off() {
        let mut status = Status::default();
        status.features.push(Feature { name: "stereo".into(), off: Some("the game's picture is in HDR (format 24)".into()), why: Some(Why::Hdr), renderer: None, failed: false });
        let said = NoPicture::default().step(&[5], |_| false, |_| Some(Read::of(status.clone(), false)));
        assert!(said[&5].contains("Turn HDR off in the game's own options"), "{said:?}");
    }

    #[test]
    fn safety_text_nobody_has_checked_has_its_english_below_it() {
        let msg = msg!("status.why.others_server");
        let german = read_there(&msg, locale::language("de").unwrap());
        assert!(german.starts_with("3D und VR sind aus") && german.ends_with(&msg.said(locale::english())), "{german}");
        assert_eq!(read_there(&msg, locale::english()), msg.said(locale::english()));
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
