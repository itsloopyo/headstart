// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Where the player's head is, on average, against the centre that every pose counts from. A game puts its own
//! camera at the centre, so a head that stays below it sees a world that is too tall.

use openxr::Vector3f;

const OVER_NANOS: i64 = 10_000_000_000;
/// Longer than this between two frames is a menu or a loading screen, or the headset was taken off.
const GAP_NANOS: i64 = 500_000_000;

#[derive(Default)]
pub struct Stand {
    before: Option<i64>,
    over: i64,
    sum: [f64; 3],
    frames: u32,
    said: bool,
}

impl Stand {
    /// A tracked head at `head`, with eyes `apart` metres apart, while the player is inside a game.
    /// A line for the log once it has been for long enough, and none after that.
    pub fn at(&mut self, now: i64, head: Vector3f, apart: f32) -> Option<String> {
        if self.said {
            return None;
        }
        self.over += self.before.replace(now).map_or(0, |before| now - before).min(GAP_NANOS);
        for (sum, part) in self.sum.iter_mut().zip([head.x, head.y, head.z]) {
            *sum += f64::from(part);
        }
        self.frames += 1;
        if self.over < OVER_NANOS {
            return None;
        }
        self.said = true;
        let [right, up, back] = self.sum.map(|sum| sum / f64::from(self.frames) * 100.0);
        Some(format!("vr: the head was {right:.0} cm to the right of, {up:.0} cm above and {:.0} cm ahead of the centre on average, over 10 s inside a game, and the eyes are {:.1} mm apart", 0.0 - back, apart * 1000.0))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SECOND: i64 = 1_000_000_000;

    #[test]
    fn a_player_who_sits_below_the_centre_is_said_once() {
        let mut stand = Stand::default();
        let lines: Vec<String> = (0..=60).filter_map(|s| stand.at(s * SECOND / 2, Vector3f { x: 0.02, y: if s % 2 == 0 { -0.30 } else { -0.42 }, z: -0.1 }, 0.064)).collect();
        assert_eq!(lines, ["vr: the head was 2 cm to the right of, -36 cm above and 10 cm ahead of the centre on average, over 10 s inside a game, and the eyes are 64.0 mm apart"]);
    }

    #[test]
    fn nothing_is_said_of_a_look_that_was_too_short() {
        let mut stand = Stand::default();
        assert!((0..20).all(|s| stand.at(s * SECOND / 2, Vector3f::default(), 0.064).is_none()));
    }

    #[test]
    fn a_minute_in_a_menu_does_not_count() {
        let mut stand = Stand::default();
        assert!(stand.at(0, Vector3f::default(), 0.064).is_none());
        assert!(stand.at(60 * SECOND, Vector3f::default(), 0.064).is_none());
    }
}
