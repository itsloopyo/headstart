// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The headset's pose as the webcam tracker sends one, and the centre it is counted from.

use headshot::pose::Pose;
use headshot::quat::from_euler_yxz;

/// A headset's pose as SteamVR gives it (`HmdMatrix34_t`): three rows of the rotation with the
/// position in metres as the fourth column, x to the right, y up and z backward.
pub type Matrix = [[f32; 4]; 3];

/// Where the headset was as the player faced the screen. HeadStart's own: SteamVR's centres are
/// the player's, kept from one game to the next, and are left as they are.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Centre {
    /// How far the head was turned to the left, in radians. How it looked up or tilted is left
    /// out: the world stays level from any centre.
    left: f64,
    at: [f64; 3],
}

impl Centre {
    pub fn of(head: &Matrix) -> Centre {
        Centre { left: turn_look_tilt(head)[0], at: [0, 1, 2].map(|row| f64::from(head[row][3])) }
    }

    /// `head` from this centre.
    pub fn to(&self, head: &Matrix) -> Matrix {
        let mut from = *head;
        for (row, at) in from.iter_mut().zip(self.at) {
            row[3] = (f64::from(row[3]) - at) as f32;
        }
        turned(-self.left, &from)
    }

    /// How far it is turned to the left, in radians, and where it is.
    pub fn place(&self) -> (f64, [f64; 3]) {
        (self.left, self.at)
    }

    /// Where a screen stands `distance` metres in front of this centre and faces it.
    pub fn in_front(&self, distance: f32) -> Matrix {
        let mut screen = turned(self.left, &[[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, -distance]]);
        for (row, at) in screen.iter_mut().zip(self.at) {
            row[3] = (f64::from(row[3]) + at) as f32;
        }
        screen
    }
}

/// `m` turned to the left about the line straight up.
fn turned(left: f64, m: &Matrix) -> Matrix {
    let (s, c) = left.sin_cos();
    let mut out = *m;
    for column in 0..4 {
        let (x, z) = (f64::from(m[0][column]), f64::from(m[2][column]));
        out[0][column] = (c * x + s * z) as f32;
        out[2][column] = (c * z - s * x) as f32;
    }
    out
}

/// The rotation as Ry(turn left) Rx(look up) Rz(tilt left), in radians.
fn turn_look_tilt(m: &Matrix) -> [f64; 3] {
    let at = |row: usize, column: usize| f64::from(m[row][column]);
    // Looking straight up or down the turn and the tilt are about one line, so the tilt is taken
    // as none.
    let sin_look = -at(1, 2);
    if sin_look.abs() < 0.99999 {
        [at(0, 2).atan2(at(2, 2)), sin_look.asin(), at(1, 0).atan2(at(1, 1))]
    } else {
        [(-at(2, 0)).atan2(at(0, 0)), sin_look.signum() * std::f64::consts::FRAC_PI_2, 0.0]
    }
}

/// The pose on the webcam's axes (headshot's handheld.rs, src/lib/response.ts): x to the head's
/// left, y up and z back, in centimetres; yaw to the right, pitch up and roll with the top of the
/// head to its left, in degrees.
pub fn pose(m: &Matrix) -> Pose {
    let [left, up, tilt] = turn_look_tilt(m);
    let (yaw, pitch, roll) = (-left.to_degrees(), up.to_degrees(), tilt.to_degrees());
    let [x, y, z] = [0, 1, 2].map(|row| f64::from(m[row][3]) * 100.0);
    Pose {
        x: -x,
        y,
        z,
        yaw,
        pitch,
        roll,
        quat: from_euler_yxz(yaw, pitch, roll),
        capture_ns: 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const LEVEL: Matrix = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]];

    /// The rotation whose columns are where the head's right, up and back now point.
    fn facing(right: [f64; 3], up: [f64; 3], back: [f64; 3]) -> Matrix {
        [0, 1, 2].map(|i| [right[i] as f32, up[i] as f32, back[i] as f32, 0.0])
    }

    fn angles(m: &Matrix) -> [f64; 3] {
        let p = pose(m);
        [p.yaw, p.pitch, p.roll]
    }

    fn assert_near(got: [f64; 3], want: [f64; 3]) {
        assert!(got.iter().zip(want).all(|(g, w)| (g - w).abs() < 1e-3), "{got:?} is not {want:?}");
    }

    #[test]
    fn a_level_head_at_the_centre_is_no_turn_and_no_lean() {
        let p = pose(&LEVEL);
        assert_near([p.x, p.y, p.z], [0.0; 3]);
        assert_near(angles(&LEVEL), [0.0; 3]);
    }

    #[test]
    fn a_turn_to_the_right_is_a_positive_yaw() {
        // Forward is where the head's back points away from: turned 30 degrees right, it goes to +x.
        let (s, c) = 30f64.to_radians().sin_cos();
        let right = facing([c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]);
        assert_near(angles(&right), [30.0, 0.0, 0.0]);
        let left = facing([c, 0.0, -s], [0.0, 1.0, 0.0], [s, 0.0, c]);
        assert_near(angles(&left), [-30.0, 0.0, 0.0]);
    }

    #[test]
    fn looking_up_is_a_positive_pitch() {
        let (s, c) = 20f64.to_radians().sin_cos();
        let up = facing([1.0, 0.0, 0.0], [0.0, c, s], [0.0, -s, c]);
        assert_near(angles(&up), [0.0, 20.0, 0.0]);
        let down = facing([1.0, 0.0, 0.0], [0.0, c, -s], [0.0, s, c]);
        assert_near(angles(&down), [0.0, -20.0, 0.0]);
    }

    #[test]
    fn the_top_of_the_head_to_its_left_is_a_positive_roll() {
        let (s, c) = 15f64.to_radians().sin_cos();
        let left = facing([c, s, 0.0], [-s, c, 0.0], [0.0, 0.0, 1.0]);
        assert_near(angles(&left), [0.0, 0.0, 15.0]);
        let right = facing([c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]);
        assert_near(angles(&right), [0.0, 0.0, -15.0]);
    }

    #[test]
    fn a_lean_is_in_centimetres_with_left_up_and_back_positive() {
        let leaning = |x: f32, y: f32, z: f32| {
            let mut m = LEVEL;
            (m[0][3], m[1][3], m[2][3]) = (x, y, z);
            let p = pose(&m);
            [p.x, p.y, p.z]
        };
        assert_near(leaning(-0.10, 0.0, 0.0), [10.0, 0.0, 0.0]);
        assert_near(leaning(0.0, 0.05, 0.0), [0.0, 5.0, 0.0]);
        assert_near(leaning(0.0, 0.0, -0.20), [0.0, 0.0, -20.0]);
    }

    /// A turn, a look and a tilt at once: the tilt is about the line of the look, as the webcam's is.
    #[test]
    fn a_turn_with_a_look_and_a_tilt_reads_as_each_of_them() {
        assert_near(angles(&posed(40.0, 25.0, 10.0, [0.0; 3])), [40.0, 25.0, 10.0]);
    }

    fn with_place(mut m: Matrix, at: [f32; 3]) -> Matrix {
        for (row, at) in m.iter_mut().zip(at) {
            row[3] = at;
        }
        m
    }

    /// A head turned `right` degrees, then looking `up`, then tilted to its `left`.
    fn posed(right: f64, up: f64, left: f64, at: [f32; 3]) -> Matrix {
        let (sy, cy) = (-right).to_radians().sin_cos();
        let (sp, cp) = up.to_radians().sin_cos();
        let (sr, cr) = left.to_radians().sin_cos();
        let m = facing(
            [cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr],
            [-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr],
            [sy * cp, -sp, cy * cp],
        );
        with_place(m, at)
    }

    #[test]
    fn a_head_at_the_centre_has_no_turn_and_no_lean_and_keeps_its_look_and_tilt() {
        let there = posed(130.0, -25.0, 10.0, [1.5, 1.2, -2.0]);
        let head = Centre::of(&there).to(&there);
        assert_near(angles(&head), [0.0, -25.0, 10.0]);
        let p = pose(&head);
        assert_near([p.x, p.y, p.z], [0.0; 3]);
    }

    /// Centred with the head tilted and looking down, a level head reads level.
    #[test]
    fn a_tilted_head_at_the_centre_does_not_tilt_the_world() {
        let centre = Centre::of(&posed(40.0, -30.0, 20.0, [0.0, 1.2, 0.0]));
        assert_near(angles(&centre.to(&posed(40.0, 0.0, 0.0, [0.0, 1.2, 0.0]))), [0.0; 3]);
        assert_near(angles(&centre.to(&posed(65.0, 15.0, -5.0, [0.0, 1.2, 0.0]))), [25.0, 15.0, -5.0]);
    }

    /// Facing a quarter turn to the right, which is +x, so its left is -z and behind it is -x.
    #[test]
    fn leans_are_along_the_centre_s_own_left_up_and_back() {
        let centre = Centre::of(&posed(90.0, 0.0, 0.0, [2.0, 1.0, 3.0]));
        let lean = |at: [f32; 3]| {
            let p = pose(&centre.to(&posed(90.0, 0.0, 0.0, at)));
            assert_near([p.yaw, p.pitch, p.roll], [0.0; 3]);
            [p.x, p.y, p.z]
        };
        assert_near(lean([2.0, 1.0, 2.9]), [10.0, 0.0, 0.0]);
        assert_near(lean([2.0, 1.05, 3.0]), [0.0, 5.0, 0.0]);
        assert_near(lean([2.2, 1.0, 3.0]), [0.0, 0.0, -20.0]);
    }

    #[test]
    fn the_screen_stands_in_front_of_the_centre_at_its_height_upright_and_facing_it() {
        let centre = Centre::of(&posed(90.0, -30.0, 15.0, [2.0, 1.0, 3.0]));
        let screen = centre.in_front(2.5);
        let place = screen.map(|row| f64::from(row[3]));
        assert_near(place, [4.5, 1.0, 3.0]);
        assert_near(angles(&screen), [90.0, 0.0, 0.0]);
        let seen = pose(&centre.to(&screen));
        assert_near([seen.x, seen.y, seen.z], [0.0, 0.0, -250.0]);
    }

    #[test]
    fn looking_straight_up_keeps_the_turn_and_has_no_tilt() {
        // Turned right by 90 degrees, then looking straight up.
        let up = facing([0.0, 0.0, 1.0], [-1.0, 0.0, 0.0], [0.0, -1.0, 0.0]);
        assert_near(angles(&up), [90.0, 90.0, 0.0]);
    }
}
