// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The headset's pose as the webcam tracker sends one.

use headshot::pose::Pose;
use headshot::quat::from_euler_yxz;

/// A headset's pose as SteamVR gives it (`HmdMatrix34_t`): three rows of the rotation with the
/// position in metres as the fourth column, x to the right, y up and z backward.
pub type Matrix = [[f32; 4]; 3];

/// The pose on the webcam's axes (headshot's handheld.rs, src/lib/response.ts): x to the head's
/// left, y up and z back, in centimetres; yaw to the right, pitch up and roll with the top of the
/// head to its left, in degrees.
pub fn pose(m: &Matrix) -> Pose {
    let at = |row: usize, column: usize| f64::from(m[row][column]);
    // The rotation is Ry(turn left) Rx(look up) Rz(tilt left). Looking straight up or down the
    // turn and the tilt are about one line, so the tilt is taken as none.
    let sin_pitch = -at(1, 2);
    let (left, up, tilt) = if sin_pitch.abs() < 0.99999 {
        (at(0, 2).atan2(at(2, 2)), sin_pitch.asin(), at(1, 0).atan2(at(1, 1)))
    } else {
        ((-at(2, 0)).atan2(at(0, 0)), sin_pitch.signum() * std::f64::consts::FRAC_PI_2, 0.0)
    };
    let (yaw, pitch, roll) = (-left.to_degrees(), up.to_degrees(), tilt.to_degrees());
    Pose {
        x: -at(0, 3) * 100.0,
        y: at(1, 3) * 100.0,
        z: at(2, 3) * 100.0,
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
        let (sy, cy) = (-40f64).to_radians().sin_cos();
        let (sp, cp) = 25f64.to_radians().sin_cos();
        let (sr, cr) = 10f64.to_radians().sin_cos();
        let turned = facing(
            [cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr],
            [-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr],
            [sy * cp, -sp, cy * cp],
        );
        assert_near(angles(&turned), [40.0, 25.0, 10.0]);
    }

    #[test]
    fn looking_straight_up_keeps_the_turn_and_has_no_tilt() {
        // Turned right by 90 degrees, then looking straight up.
        let up = facing([0.0, 0.0, 1.0], [-1.0, 0.0, 0.0], [0.0, -1.0, 0.0]);
        assert_near(angles(&up), [90.0, 90.0, 0.0]);
    }
}
