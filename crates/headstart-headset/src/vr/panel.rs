// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Which way the panel with the game's HUD is from the centre. Its home is level and straight ahead,
//! and there it stands still for as long as the player looks at it or a little past its edges. Once
//! they look well past them it comes to where they look, and goes home when they look there again.

use openxr::{Posef, Quaternionf, Vector3f};

use super::{pose, HUD_DISTANCE};

/// The panel leaves home once the player looks further from there than this, and goes back once they
/// look nearer than [`BACK`].
const AWAY: Way = Way { left: 43.0, up: 31.0 };
const BACK: Way = Way { left: 20.0, up: 14.0 };
/// How far from a panel that has come to rest away from home the player can look before it comes
/// after, in degrees.
const SLACK: f32 = 10.0;
/// It rests once it is this near to where they look, in degrees.
const THERE: f32 = 1.0;
/// Of the spring that moves it, for each second: nine tenths of the way take a quarter of one.
const PULL: f32 = 15.6;
/// It stands still once it is this near to where it goes, in degrees, which is less than a pixel.
const STILL: f32 = 0.01;
/// Looking further up or down than this, a small roll of the head is a large turn to the side.
const STEEP: f32 = 75.0;

/// A direction from the centre, in degrees.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Way {
    pub left: f32,
    pub up: f32,
}

impl Way {
    /// Which way from the centre what a head that is at `head` from there looks at is, as far away as
    /// the panel. None for a head that is further from the centre than the panel, which may look at
    /// two such places or none.
    pub fn looks(head: &Posef) -> Option<Way> {
        let (at, ahead) = (head.position, pose::turned(head.orientation, Vector3f { x: 0.0, y: 0.0, z: -1.0 }));
        let beyond = at.x * at.x + at.y * at.y + at.z * at.z - HUD_DISTANCE * HUD_DISTANCE;
        if beyond > 0.0 {
            return None;
        }
        let along = at.x * ahead.x + at.y * ahead.y + at.z * ahead.z;
        let far = (along * along - beyond).sqrt() - along;
        let [x, y, z] = [at.x + ahead.x * far, at.y + ahead.y * far, at.z + ahead.z * far];
        Some(Way { left: (-x).atan2(-z).to_degrees(), up: y.atan2(x.hypot(z)).to_degrees() })
    }

    fn within(self, most: Way) -> bool {
        self.left.abs() < most.left && self.up.abs() < most.up
    }

    fn beyond(self, least: Way) -> bool {
        self.left.abs() > least.left || self.up.abs() > least.up
    }

    /// From `other` to here, the short way round.
    fn from(self, other: Way) -> Way {
        Way { left: (self.left - other.left + 180.0).rem_euclid(360.0) - 180.0, up: self.up - other.up }
    }

    /// The angle between the two, near enough for ones that are close.
    fn apart(self, other: Way) -> f32 {
        let off = self.from(other);
        (off.left * self.up.to_radians().cos()).hypot(off.up)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
enum Goes {
    #[default]
    Home,
    /// Along with where the player looks.
    After,
    /// To where they looked as it caught up, and stays there.
    To(Way),
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Panel {
    at: Way,
    /// In degrees a second.
    speed: Way,
    goes: Goes,
}

impl Panel {
    /// Where it is `seconds` later, with the player looking at `looks` by then.
    pub fn after(self, seconds: f32, looks: Way) -> Panel {
        let looks = if looks.up.abs() > STEEP { Way { left: self.at.left, ..looks } } else { looks };
        let goes = match self.goes {
            Goes::Home if looks.beyond(AWAY) => Goes::After,
            Goes::Home => Goes::Home,
            _ if looks.within(BACK) => Goes::Home,
            Goes::After if self.at.apart(looks) < THERE => Goes::To(looks),
            Goes::To(way) if way.apart(looks) > SLACK => Goes::After,
            goes => goes,
        };
        let to = match goes {
            Goes::Home => Way::default(),
            Goes::After => looks,
            Goes::To(way) => way,
        };
        let off = self.at.from(to);
        let (left, left_speed) = pulled(off.left, self.speed.left, seconds);
        let (up, up_speed) = pulled(off.up, self.speed.up, seconds);
        if [left, up, left_speed / PULL, up_speed / PULL].iter().all(|v| v.abs() < STILL) {
            return Panel { at: to, speed: Way::default(), goes };
        }
        let at = Way { left: to.left + left, up: to.up + up };
        Panel { at: Way { left: at.from(Way::default()).left, up: at.up }, speed: Way { left: left_speed, up: up_speed }, goes }
    }

    /// The turn that has it straight ahead, from the centre.
    pub fn turn(self) -> Quaternionf {
        pose::facing(self.at.left, self.at.up)
    }
}

/// How far off its end a spring is after `seconds`, and how fast it goes: one that is damped just
/// enough not to swing. It comes out the same however the time is cut up.
fn pulled(off: f32, speed: f32, seconds: f32) -> (f32, f32) {
    let (along, left) = ((speed + PULL * off) * seconds, (-PULL * seconds).exp());
    ((off + along) * left, (speed - PULL * along) * left)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::vr::pose::tests::{about, at, same};

    const FRAME: f32 = 1.0 / 90.0;
    const HOME: Way = Way { left: 0.0, up: 0.0 };

    fn way(left: f32, up: f32) -> Way {
        Way { left, up }
    }

    /// Where it is after `seconds` of looking one way, having made no step on the way there.
    #[track_caller]
    fn looked(mut panel: Panel, looks: Way, seconds: f32) -> Panel {
        for _ in 0..(seconds / FRAME).round() as u32 {
            let next = panel.after(FRAME, looks);
            assert_smooth(panel, next);
            panel = next;
        }
        panel
    }

    /// It went no further in a frame than its speed takes it.
    #[track_caller]
    fn assert_smooth(before: Panel, after: Panel) {
        let gone = after.at.from(before.at);
        let fastest = [before, after].map(|p| p.speed.left.hypot(p.speed.up)).into_iter().fold(0.0, f32::max);
        assert!(gone.left.hypot(gone.up) < 1.2 * fastest * FRAME + 2.0 * STILL, "{before:?} to {after:?}");
    }

    #[test]
    fn it_does_not_move_while_the_player_looks_at_it_or_a_little_past_its_edges() {
        let mut panel = Panel::default();
        for i in 0..2000 {
            let (s, c) = (i as f32 * 0.05).sin_cos();
            panel = panel.after(FRAME, way(42.9 * s, 30.9 * c));
            assert_eq!(panel, Panel::default());
        }
        assert_eq!(panel.turn(), Quaternionf::IDENTITY);
    }

    #[test]
    fn it_comes_to_where_the_player_looks_and_is_most_of_the_way_there_in_a_quarter_of_a_second() {
        for looks in [way(44.0, 0.0), way(-44.0, 0.0), way(0.0, -45.0), way(0.0, 32.0), way(-80.0, 40.0)] {
            let first = Panel::default().after(FRAME, looks);
            assert!(first.at.apart(HOME) < 0.02 * looks.apart(HOME), "it starts slowly: {first:?}");
            let soon = looked(Panel::default(), looks, 0.25);
            let gone = 1.0 - looks.apart(soon.at) / looks.apart(HOME);
            assert!((0.88..0.93).contains(&gone), "{gone} of the way to {looks:?}");
            assert_eq!(looked(soon, looks, 1.0).at, looks);
        }
    }

    #[test]
    fn it_is_in_the_same_place_whatever_the_headsets_rate_is() {
        let looks = way(0.0, -45.0);
        let at = |rate: u32| (0..rate / 6).fold(Panel::default(), |p, _| p.after(1.0 / rate as f32, looks)).at;
        assert!(at(72).apart(at(144)) < 0.01, "{:?} and {:?}", at(72), at(144));
        // A PC that stalls.
        assert_eq!(Panel::default().after(30.0, looks).at, looks);
    }

    #[test]
    fn away_from_home_it_lets_the_player_look_about_before_it_comes_after() {
        let rests = looked(Panel::default(), way(0.0, -45.0), 1.0);
        for near in [way(0.0, -54.9), way(0.0, -35.1), way(12.0, -45.0)] {
            assert_eq!(looked(rests, near, 1.0), rests);
        }
        for far in [way(0.0, -55.1), way(0.0, -34.9), way(-16.0, -45.0)] {
            assert_eq!(looked(rests, far, 1.0).at, far);
        }
    }

    #[test]
    fn it_goes_exactly_home_once_the_player_looks_well_inside_and_not_before() {
        for (looks, near) in [(way(50.0, 0.0), way(20.1, 0.0)), (way(0.0, -45.0), way(0.0, -14.1))] {
            let back = looked(looked(Panel::default(), looks, 1.0), near, 1.0);
            assert_eq!(back.at, near);
            assert_eq!(looked(back, way(near.left * 0.99, near.up * 0.99), 1.0), Panel::default());
            // Not until both are.
            let aside = way(19.0, -13.0);
            assert_eq!(looked(back, way(aside.left, -25.0), 1.0).at, way(aside.left, -25.0));
            assert_eq!(looked(back, aside, 1.0), Panel::default());
        }
    }

    #[test]
    fn a_look_that_trembles_at_a_border_moves_it_once() {
        for (border, across) in [(way(43.0, 0.0), way(0.5, 0.0)), (way(0.0, -31.0), way(0.0, 0.5)), (way(20.0, 0.0), way(0.5, 0.0)), (way(0.0, 14.0), way(0.0, 0.5))] {
            for start in [Panel::default(), looked(Panel::default(), way(border.left * 1.2, border.up * 1.2), 1.0), looked(Panel::default(), way(60.0, 0.0), 1.0)] {
                let mut panel = start;
                let mut turns = 0;
                for i in 0..900 {
                    let side = if i % 2 == 0 { 1.0 } else { -1.0 };
                    let next = panel.after(FRAME, way(border.left + side * across.left, border.up + side * across.up));
                    assert_smooth(panel, next);
                    turns += u32::from(std::mem::discriminant(&next.goes) != std::mem::discriminant(&panel.goes));
                    panel = next;
                }
                assert!(turns <= 2, "{turns} changes at {border:?} from {start:?}");
                assert_eq!(panel, panel.after(FRAME, border), "it is still");
            }
        }
    }

    #[test]
    fn it_goes_round_behind_the_player_the_short_way() {
        let mut panel = Panel::default();
        for i in 0..720 {
            let next = panel.after(FRAME, way((i as f32 + 180.0).rem_euclid(360.0) - 180.0, 0.0));
            assert_smooth(panel, next);
            assert!(next.speed.left > -1e-3, "it turns back: {next:?}");
            panel = next;
            if i > 90 && i < 340 {
                assert!(panel.at.apart(way(i as f32, 0.0)) < 90.0 * 2.0 / PULL + 0.5, "{i}: {panel:?}");
            }
        }
    }

    #[test]
    fn a_player_who_looks_at_their_feet_does_not_spin_it() {
        let down = looked(Panel::default(), way(40.0, -70.0), 1.0);
        let feet = looked(down, way(-130.0, -88.0), 1.0);
        assert_eq!(feet.at, way(40.0, -88.0));
        assert_eq!(looked(feet, way(-100.0, -60.0), 1.0).at, way(-100.0, -60.0));
    }

    #[test]
    fn where_the_player_looks_is_told_at_the_panels_distance_and_has_no_roll() {
        let near = |a: Way, b: Way| assert!(a.apart(b) < 1e-3, "{a:?} is not {b:?}");
        for looks in [HOME, way(30.0, 0.0), way(-120.0, 35.0), way(170.0, -60.0)] {
            let turn = pose::facing(looks.left, looks.up);
            near(Way::looks(&at(0.0, 0.0, 0.0, turn)).unwrap(), looks);
            let tipped = pose::within(&at(0.0, 0.0, 0.0, turn), &at(0.0, 0.0, 0.0, about([0.0, 0.0, 1.0], 25.0)));
            near(Way::looks(&tipped).unwrap(), looks);
        }
        // From half a metre to the right, straight ahead is to the right of the centre.
        near(Way::looks(&at(0.5, 0.0, 0.0, Quaternionf::IDENTITY)).unwrap(), way(-(0.25f32).asin().to_degrees(), 0.0));
    }

    #[test]
    fn wherever_the_head_is_the_player_looks_at_the_middle_of_a_panel_that_has_come() {
        let turns = [HOME, way(0.0, -15.0), way(0.0, -30.0), way(20.0, 0.0), way(-60.0, 25.0)];
        for (x, y, z) in [(0.0, 0.0, 1.0), (0.0, 0.0, 1.5), (0.0, 0.0, 1.99), (1.0, 0.0, 0.0), (-1.5, 0.0, 0.0), (1.0, 0.3, 1.0), (0.0, -0.8, -1.0)] {
            for turned in turns {
                let head = at(x, y, z, pose::facing(turned.left, turned.up));
                let looks = Way::looks(&head).unwrap();
                let stands = pose::in_front(&at(0.0, 0.0, 0.0, pose::facing(looks.left, looks.up)), HUD_DISTANCE);
                let seen = pose::seen_from(&head, &stands).position;
                assert!(seen.x.abs() < 1e-3 && seen.y.abs() < 1e-3 && seen.z < 0.0, "from {head:?} it is at {seen:?}");
            }
        }
    }

    #[test]
    fn a_player_who_stands_back_moves_it_no_sooner() {
        let home = |back: f32, turned: Way| Panel::default().after(FRAME, Way::looks(&at(0.0, 0.0, back, pose::facing(turned.left, turned.up))).unwrap()) == Panel::default();
        for back in [0.0, 1.0, 1.5, 2.0] {
            assert!(home(back, HOME), "{back} m back, straight ahead");
            // Just past the corner of a 16:9 HUD, 2.8 m wide and 1.575 m tall.
            let [aside, down] = [1.5f32, 0.86].map(|v| v.atan2(HUD_DISTANCE + back).to_degrees());
            assert!(home(back, way(aside, -down)), "{back} m back");
            assert!(!home(back, way(2.0 * aside, 0.0)), "{back} m back, well past it");
        }
        assert!(home(1.0, way(20.0, 0.0)));
    }

    #[test]
    fn a_head_beyond_the_panels_distance_looks_at_no_one_place() {
        for (x, y, z) in [(0.0, 0.0, 2.1), (2.1, 0.0, 0.0), (0.0, 1.5, 1.5)] {
            for turned in [HOME, way(180.0, 0.0), way(90.0, -20.0)] {
                assert_eq!(Way::looks(&at(x, y, z, pose::facing(turned.left, turned.up))), None);
            }
        }
    }

    #[test]
    fn its_turn_has_it_where_the_player_looks_and_level() {
        let panel = looked(Panel::default(), way(90.0, -45.0), 1.0);
        let stands = pose::in_front(&at(1.0, 1.6, 0.0, panel.turn()), 2.0);
        let (s, c) = 45f32.to_radians().sin_cos();
        assert!(same(&stands, &at(1.0 - 2.0 * c, 1.6 - 2.0 * s, 0.0, panel.turn())), "{stands:?}");
        let across = pose::turned(panel.turn(), Vector3f { x: 1.0, y: 0.0, z: 0.0 });
        assert!(across.y.abs() < 1e-6, "{across:?}");
    }
}
