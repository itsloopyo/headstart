// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Poses as OpenXR gives them: a turn, then a place.

use openxr::{Posef, Quaternionf, Vector3f};

/// The turn of `b`, then that of `a`.
fn turns(a: Quaternionf, b: Quaternionf) -> Quaternionf {
    Quaternionf {
        x: a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        y: a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        z: a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        w: a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    }
}

/// Where the point `v` goes as it is turned by `q`.
pub fn turned(q: Quaternionf, v: Vector3f) -> Vector3f {
    let [right, up, back] = rows(q);
    let along = |row: [f32; 3]| row[0] * v.x + row[1] * v.y + row[2] * v.z;
    Vector3f { x: along(right), y: along(up), z: along(back) }
}

/// The turn as a matrix.
fn rows(q: Quaternionf) -> [[f32; 3]; 3] {
    let Quaternionf { x, y, z, w } = q;
    [
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y)],
        [2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x)],
        [2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y)],
    ]
}

/// `inner`, which is given from `outer`, from where `outer` is given.
pub fn within(outer: &Posef, inner: &Posef) -> Posef {
    let (o, i) = (outer.position, turned(outer.orientation, inner.position));
    Posef { orientation: turns(outer.orientation, inner.orientation), position: Vector3f { x: o.x + i.x, y: o.y + i.y, z: o.z + i.z } }
}

/// Where `other` is from `from`, both given from one place.
pub fn seen_from(from: &Posef, other: &Posef) -> Posef {
    let q = from.orientation;
    let back = Quaternionf { x: -q.x, y: -q.y, z: -q.z, w: q.w };
    let (a, b) = (from.position, other.position);
    Posef { orientation: turns(back, other.orientation), position: turned(back, Vector3f { x: b.x - a.x, y: b.y - a.y, z: b.z - a.z }) }
}

/// The turn that faces so many degrees to the left, and then up, with no roll.
pub fn facing(left: f32, up: f32) -> Quaternionf {
    let [y, x] = [left, up].map(|a| (a.to_radians() / 2.0).sin_cos());
    turns(Quaternionf { x: 0.0, y: y.0, z: 0.0, w: y.1 }, Quaternionf { x: x.0, y: 0.0, z: 0.0, w: x.1 })
}

/// `distance` metres in front of `centre` and facing it.
pub fn in_front(centre: &Posef, distance: f32) -> Posef {
    within(centre, &Posef { orientation: Quaternionf::IDENTITY, position: Vector3f { x: 0.0, y: 0.0, z: -distance } })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// A turn of `degrees` about an axis of length one.
    pub(crate) fn about(axis: [f32; 3], degrees: f32) -> Quaternionf {
        let (s, c) = (degrees.to_radians() / 2.0).sin_cos();
        Quaternionf { x: axis[0] * s, y: axis[1] * s, z: axis[2] * s, w: c }
    }

    pub(crate) fn at(x: f32, y: f32, z: f32, orientation: Quaternionf) -> Posef {
        Posef { orientation, position: Vector3f { x, y, z } }
    }

    /// Whether they are one place and one turn, which `q` and `-q` both are.
    pub(crate) fn same(a: &Posef, b: &Posef) -> bool {
        let (p, q) = (a.position, b.position);
        let (u, v) = (a.orientation, b.orientation);
        let near = |x: f32, y: f32| (x - y).abs() < 1e-4;
        near(p.x, q.x) && near(p.y, q.y) && near(p.z, q.z) && near((u.x * v.x + u.y * v.y + u.z * v.z + u.w * v.w).abs(), 1.0)
    }

    const UP: [f32; 3] = [0.0, 1.0, 0.0];
    const RIGHT: [f32; 3] = [1.0, 0.0, 0.0];

    fn assert_near(v: Vector3f, want: [f32; 3]) {
        assert!([v.x - want[0], v.y - want[1], v.z - want[2]].iter().all(|d| d.abs() < 1e-5), "{v:?} is not {want:?}");
    }

    #[test]
    fn a_turn_about_up_is_to_the_left() {
        assert_near(turned(about(UP, 90.0), Vector3f { x: 0.0, y: 0.0, z: -1.0 }), [-1.0, 0.0, 0.0]);
        assert_near(turned(about(RIGHT, 90.0), Vector3f { x: 0.0, y: 0.0, z: -1.0 }), [0.0, 1.0, 0.0]);
        assert_eq!(facing(50.0, -20.0), turns(about(UP, 50.0), about(RIGHT, -20.0)));
    }

    #[test]
    fn what_is_seen_from_a_pose_goes_back_to_where_it_is_within_it() {
        let outer = at(1.0, 2.0, 3.0, turns(about(UP, 50.0), about(RIGHT, -20.0)));
        let other = at(-2.0, 0.5, 1.0, about([0.0, 0.0, 1.0], 35.0));
        assert!(same(&within(&outer, &seen_from(&outer, &other)), &other));
        assert!(same(&seen_from(&outer, &outer), &Posef::IDENTITY));
        // One metre ahead of a head turned a quarter to the left is one metre to the left.
        let ahead = within(&at(0.0, 0.0, 0.0, about(UP, 90.0)), &at(0.0, 0.0, -1.0, Quaternionf::IDENTITY));
        assert_near(ahead.position, [-1.0, 0.0, 0.0]);
    }
}
