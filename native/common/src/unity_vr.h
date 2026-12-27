// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "unity_frame.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_view.h"

// A player's head and eyes, as HeadStart's app says them, in Unity's world: x to the right and y up as in
// OpenXR, and z ahead where OpenXR has it back. Used by both Unity backends (IL2CPP and Mono).
namespace uht::unity {

struct Placed {
    Vector3 position{};
    Quaternion rotation{0, 0, 0, 1};
};

inline Vector3 FromOpenXr(const float (&at)[3]) { return {at[0], at[1], -at[2]}; }
// The mirror image of a turn: its axis' z changes sign and so does the way round.
inline Quaternion TurnFromOpenXr(const float (&q)[4]) { return {-q[0], -q[1], q[2], q[3]}; }

inline Quaternion Times(const Quaternion& a, const Quaternion& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline Vector3 Turned(const Quaternion& q, const Vector3& v) {
    const vr::Vec t = vr::Turned(vr::Quat{q.x, q.y, q.z, q.w}, vr::Vec{v.x, v.y, v.z});
    return {t[0], t[1], t[2]};
}

// Remove roll about the camera's forward axis relative to the local up direction.
inline Quaternion Level(const Quaternion& q, const Vector3& up) {
    // The shortest turn from y to `up`; about x where that is straight down.
    const float length = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
    Quaternion upright{up.z / length, 0, -up.x / length, 1 + up.y / length};
    if (upright.w < 1e-6f) upright = {1, 0, 0, 0};
    const float size = std::sqrt(upright.x * upright.x + upright.z * upright.z + upright.w * upright.w);
    upright = {upright.x / size, 0, upright.z / size, upright.w / size};
    const Quaternion as = Times({-upright.x, 0, -upright.z, upright.w}, q);
    const vr::Quat l = vr::Level({as.x, as.y, as.z, as.w}, 1);
    return Times(upright, {l[0], l[1], l[2], l[3]});
}

inline Quaternion WorldBasis(const Quaternion& level, const vr::Pose& head) {
    const auto [z, x] = vr::WorldYaw(head.turn, level.z, level.x);
    return {x, level.y, z, level.w};
}

// Where an eye is. `from` is the game's camera and `level` its Level; `lean` is how far the head has moved
// from there in the camera's level frame, in the game's own units, which are `scale` to a metre.
inline Placed EyeInWorld(const Vector3& from, const Quaternion& level, const Vector3& lean, const vr::Pose& head, const vr::Pose& fromHead, float scale) {
    const Quaternion turn = Times(WorldBasis(level, head), TurnFromOpenXr(head.turn));
    const Vector3 leaned = Turned(level, lean);
    const Vector3 eye = Turned(turn, FromOpenXr(fromHead.at));
    return {{from.x + leaned.x + eye.x * scale, from.y + leaned.y + eye.y * scale, from.z + leaned.z + eye.z * scale},
            Times(turn, TurnFromOpenXr(fromHead.turn))};
}

// Where a point of the world is in an eye's picture; nowhere when it is behind the eye.
inline vr::Mark MarkOn(const Placed& eye, const Vector3& point) {
    const Quaternion& q = eye.rotation;
    const Vector3 v = Turned({-q.x, -q.y, -q.z, q.w}, {point.x - eye.position.x, point.y - eye.position.y, point.z - eye.position.z});
    if (!(v.z > 1e-4f)) return {};
    return {true, v.x / v.z, v.y / v.z};
}

// The vertical field of view, in degrees, of a camera that looks straight ahead and has all of the eye's
// picture in its own, whose width is `aspect` times its height.
inline float FieldAround(const vr::Edges& e, float aspect) {
    const float up = std::fmax(e.up, -e.down), across = std::fmax(e.right, -e.left);
    return 2 * std::atan(std::fmax(up, across / aspect)) * 57.29577951f;
}

// From where in the world a player sees something before the eyes are drawn, how far to each side it reaches, and
// FieldAround that.
struct Sight {
    Placed at;
    vr::Edges edges;
    float field = 0;
};

// All that both eyes see, as from between them, and some more: the head has turned on a little by the time they are drawn.
inline Sight SightOfEyes(const Placed (&eyes)[2], const vr::Edges (&edges)[2], float aspect) {
    constexpr float kMore = 1.2f, kMost = 170;
    const float field = std::fmin(std::fmax(FieldAround(edges[0], aspect), FieldAround(edges[1], aspect)) * kMore, kMost);
    const float up = std::tan(field / 2 / 57.29577951f), across = up * aspect;
    const Vector3 &a = eyes[0].position, &b = eyes[1].position;
    return {{{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2}, eyes[0].rotation}, {-across, across, up, -up}, field};
}

using vr::kHudDistance;
using vr::kHudWidth;

// Keep the panel in tracking space relative to the eyes. Lean stays in the game's frame.
inline Sight SightOfHud(const Vector3& from, const Quaternion& level, const Quaternion& panel, const vr::Pose& pose, float scale, float aspect) {
    const Vector3 head = FromOpenXr(pose.at);
    const Vector3 leaned = Turned(level, head), faces = Turned({-panel.x, -panel.y, -panel.z, panel.w}, head);
    const vr::Edges edges = vr::EdgesOfHud({faces.x, faces.y, faces.z}, aspect);
    return {{{from.x + leaned.x * scale, from.y + leaned.y * scale, from.z + leaned.z * scale}, Times(WorldBasis(level, pose), panel)}, edges, FieldAround(edges, aspect)};
}

struct OnPanel {
    Placed at;
    // How many times as large as the game has it.
    float grow = 1;
};

// Where a canvas goes that the game has `reach` in front of its own camera, across all of that one's picture, for
// `eye` to see it on the HUD's panel. It is as near to the eye as it was to the camera, so what it is drawn in front of
// it still is. `across` is the first entry of the camera's projection; the rest is as in SightOfHud.
inline OnPanel CanvasOnPanel(const Vector3& eye, const Vector3& from, const Quaternion& level, const Quaternion& panel, const vr::Pose& pose,
                             float scale, float reach, float across) {
    const Quaternion basis = WorldBasis(level, pose);
    const Quaternion turn = Times(basis, panel);
    // Pivot the panel about the tracked head, which leaned in the original camera frame.
    const Vector3 head = FromOpenXr(pose.at);
    const Vector3 lean = Turned(level, head), offset = Turned(basis, head);
    const Vector3 centre = Turned(turn, {0, 0, kHudDistance});
    const Vector3 ahead{(centre.x + lean.x - offset.x) * scale, (centre.y + lean.y - offset.y) * scale, (centre.z + lean.z - offset.z) * scale};
    const float share = reach / (kHudDistance * scale);
    const auto along = [share](float e, float f, float a) { return e + (f + a - e) * share; };
    return {{{along(eye.x, from.x, ahead.x), along(eye.y, from.y, ahead.y), along(eye.z, from.z, ahead.z)}, turn}, across * (kHudWidth / 2) / kHudDistance};
}

}  // namespace uht::unity
