// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "basis.h"
#include "eyes.h"
#include "vr/standing.h"

// Where each eye of a player with a headset on is in the game's world.
namespace uht::saber::combine::eyes {

struct Lens {
    vr::Fov fov{};           // what is drawn: all that the eye sees, with where it looks in the middle
    float vertical = 0;      // the whole of it upwards, radians
    float aspect = 0;
};

// The engine works some of what it culls with out from the field of view alone, as if an eye looked at the middle of its
// picture. So it does.
inline Lens LensOf(const vr::Fov& fov) {
    Lens lens;
    lens.fov = vr::Centred(fov);
    lens.vertical = 2 * lens.fov.up;
    lens.aspect = std::tan(lens.fov.right) / std::tan(lens.fov.up);
    return lens;
}

inline basis::Basis BasisAt(const headset::Place& place, double mirror) {
    namespace cu = ::cameraunlock::unreal;
    basis::Basis b{};
    basis::Unmap(cu::QuatRotateVec(place.turn, {1, 0, 0}), mirror, 1, b.forward);
    basis::Unmap(cu::QuatRotateVec(place.turn, {0, 1, 0}), mirror, 1, b.right);
    basis::Unmap(cu::QuatRotateVec(place.turn, {0, 0, 1}), mirror, 1, b.up);
    basis::Unmap(place.at, mirror, 100, b.eye);
    return b;
}

struct Standing {
    basis::Basis head{};
    std::array<basis::Basis, 2> eyes{};
};

// The player faces the way the game's camera does and sits level, whatever the camera's pitch and roll.
inline Standing StandIn(const basis::Basis& clean, const vr::View& view) {
    constexpr double kCmPerMetre = 100;
    const basis::Neutral n = basis::ToNeutral(clean);
    const auto base = headset::Base({n.rotation.pitch, n.rotation.yaw, n.rotation.roll});
    const headset::Place head =
        headset::Head(view, base, {n.location.x, n.location.y, n.location.z}, headset::Lean(view, base, kCmPerMetre));
    Standing s;
    s.head = BasisAt(head, n.mirror);
    for (std::size_t i = 0; i < 2; ++i) s.eyes[i] = BasisAt(headset::EyeOf(view, i, head, kCmPerMetre), n.mirror);
    return s;
}

// The camera that the game gets its picture ready from: what it draws of the land, and its shadows, is settled before the
// eyes are. One lens from the middle of the head that sees what both do, and a little more, as the head has moved on by the
// time they are drawn.
inline Wide LensOfBoth(const vr::View& view) {
    // How far a quick head turns in a frame, about both axes at once: 4.5 and 3.5 degrees, some 300 a second at 72 frames.
    constexpr float kYaw = 0.0785f, kPitch = 0.0611f, kMost = 1.4f;
    float across = 0, up = 0;
    for (const vr::Eye& eye : view.eyes) {
        const vr::Fov fov = LensOf(eye.fov).fov;
        const auto& q = eye.fromHead.turn;
        for (const float x : {-1.0f, 1.0f})
            for (const float y : {-1.0f, 1.0f}) {
                const vr::Vec corner = vr::Turned({q[0], q[1], q[2], q[3]}, {x * std::tan(fov.right), y * std::tan(fov.up), -1});
                for (const float yaw : {-kYaw, 0.0f, kYaw})
                    for (const float pitch : {-kPitch, 0.0f, kPitch}) {
                        const vr::Vec at = vr::Turned({0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}, vr::Turned({std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)}, corner));
                        const float ahead = std::max(-at[2], 0.01f);
                        across = std::max(across, std::atan(std::fabs(at[0]) / ahead)), up = std::max(up, std::atan(std::fabs(at[1]) / ahead));
                    }
            }
    }
    across = std::min(across, kMost), up = std::min(up, kMost);
    return {2 * up, std::tan(across) / std::tan(up)};
}

// The camera that puts a point of the world on the HUD's panel where the player sees it through that. `aspect` is the
// picture's shape.
struct PanelSight {
    basis::Basis from{};
    vr::Edges edges{};
};
inline PanelSight ThroughPanel(const basis::Basis& clean, const vr::View& view, float aspect) {
    const Standing standing = StandIn(clean, view);
    const basis::Neutral n = basis::ToNeutral(clean);
    const auto base = headset::Base({n.rotation.pitch, n.rotation.yaw, n.rotation.roll});
    PanelSight s;
    s.from = BasisAt({{}, ::cameraunlock::unreal::QuatMul(base, headset::Turn(view.panel))}, n.mirror);
    std::ranges::copy(standing.head.eye, s.from.eye);
    const vr::Vec off = vr::Turned({-view.panel[0], -view.panel[1], -view.panel[2], view.panel[3]}, {view.head.at[0], view.head.at[1], view.head.at[2]});
    s.edges = vr::EdgesOfHud({off[0], off[1], -off[2]}, aspect);
    return s;
}

// The part of the engine's projection that says where the picture ends. The rest is its near and far.
inline void PutEdges(const vr::Edges& e, float (&projection)[16]) {
    projection[0] = 2 / (e.right - e.left);
    projection[5] = 2 / (e.up - e.down);
    projection[8] = -(e.right + e.left) / (e.right - e.left);
    projection[9] = -(e.up + e.down) / (e.up - e.down);
}

// How far off in 3D what sits on the screen is, in metres, for a camera that the game has look at a point `away` from it:
// the truck from behind, and the dashboard from the seat.
inline double ScreenAway(double away) { return std::clamp(away, 1.0, 6.0); }

}  // namespace uht::saber::combine::eyes
