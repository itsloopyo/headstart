// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>

// What an engine needs to draw one eye, apart from any engine.
namespace uht::vr {

// x y z w, as OpenXR and Unity both have it.
using Quat = std::array<float, 4>;

using Vec = std::array<float, 3>;

inline Vec Turned(const Quat& q, const Vec& v) {
    const Vec u{q[0], q[1], q[2]};
    const auto cross = [](const Vec& a, const Vec& b) {
        return Vec{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const Vec once = cross(u, v), twice = cross(u, once);
    Vec out;
    for (std::size_t i = 0; i < 3; ++i) out[i] = v[i] + 2 * (q[3] * once[i] + twice[i]);
    return out;
}

inline constexpr float kAimMetres = 5.0f;

// Conjugate the camera by headset yaw, so applying the full pose afterwards gives
// yaw * camera * remaining tilt. Extract the twist about OpenXR Y so looking
// through vertical won't reverse yaw. Both engines mirror the direction of rotation.
template <typename T>
inline std::array<T, 2> WorldYaw(const float (&head)[4], T along, T aside) {
    const T y = head[1], w = head[3];
    const T length = w * w + y * y;
    if (length < 1e-12) return {along, aside};  // No unique twist upside down.
    const T c = w * w - y * y, s = -2 * w * y;
    return {(c * along - s * aside) / length, (s * along + c * aside) / length};
}

// Keep the game's yaw and pitch. The horizon rolls only with the headset.
inline Quat Level(const Quat& q, std::size_t up) {
    const std::size_t along = (up + 1) % 3, aside = (up + 2) % 3;
    Vec axis{};
    axis[along] = 1;
    const Vec look = Turned(q, axis);
    float ahead = look[along], sideways = look[aside];
    if (std::hypot(ahead, sideways) < 1e-3f) {
        // It looks straight up or down, and faces where the top of its head points, or away from there.
        axis = {};
        axis[up] = 1;
        const Vec top = Turned(q, axis);
        const float sign = look[up] > 0 ? -1.0f : 1.0f;
        ahead = sign * top[along];
        sideways = sign * top[aside];
    }
    const float yaw = std::atan2(sideways, ahead) / 2;
    const float pitch = std::atan2(-look[up], std::hypot(look[along], look[aside])) / 2;
    Quat base{0, 0, 0, std::cos(yaw) * std::cos(pitch)};
    base[up] = std::sin(yaw) * std::cos(pitch);
    base[aside] = std::cos(yaw) * std::sin(pitch);
    base[along] = -std::sin(yaw) * std::sin(pitch);
    return base;
}

// Where an eye's picture ends: how far to each side it reaches one unit ahead of the eye, left and
// down below zero.
struct Edges {
    float left = 0, right = 0, up = 0, down = 0;
};

inline Edges EdgesOf(float angleLeft, float angleRight, float angleUp, float angleDown) {
    return {std::tan(angleLeft), std::tan(angleRight), std::tan(angleUp), std::tan(angleDown)};
}

// The panel the game's HUD is on, in metres: HUD_WIDTH and HUD_DISTANCE of crates/headstart-headset/src/vr/mod.rs. It
// faces where the player stands, from the way that a View's `panel` turns to.
constexpr float kHudWidth = 1.6f, kHudDistance = 2;

// How far that panel reaches to each side for a head this many metres to the right of, above and ahead of where the
// player stands, as one who faces the panel from there has it, one unit ahead of the head. `aspect` is the shape of the
// game's picture.
inline Edges EdgesOfHud(const Vec& head, float aspect) {
    // A head that leans through the panel sees nothing on it, and no lens is as wide as that.
    constexpr float kNearest = 0.1f;
    const float away = std::fmax(kHudDistance - head[2], kNearest), side = kHudWidth / 2, top = side / aspect;
    return {(-side - head[0]) / away, (side - head[0]) / away, (top - head[1]) / away, (-top - head[1]) / away};
}

// A projection matrix for that picture by OpenGL's conventions, which Unity's cameras are given theirs in:
// looks down -z, depth from -1 to 1. Column by column.
inline std::array<float, 16> Projection(const Edges& e, float nearPlane, float farPlane) {
    const float across = e.right - e.left, tall = e.up - e.down, deep = farPlane - nearPlane;
    std::array<float, 16> m{};
    m[0] = 2 / across;
    m[5] = 2 / tall;
    m[8] = (e.right + e.left) / across;
    m[9] = (e.up + e.down) / tall;
    m[10] = -(farPlane + nearPlane) / deep;
    m[11] = -1;
    m[14] = -2 * farPlane * nearPlane / deep;
    return m;
}

}  // namespace uht::vr
