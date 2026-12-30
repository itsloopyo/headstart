// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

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

inline constexpr float kFarAimMetres = 100.0f;

class AimDepth {
public:
    float Update(float metres, double nowMs) {
        constexpr double kEaseMs = 100;
        const double elapsed = nowMs - lastMs_;
        lastMs_ = nowMs;
        // Interpolate binocular disparity (proportional to inverse distance).
        // Easing metres would jump almost all the way to infinity on the first frame.
        const float target = 1 / std::clamp(metres, 0.2f, kFarAimMetres);
        // A moving target or a little raycast noise must not restart the clock.
        if (remaining_ == 0) remaining_ = kEaseMs;
        if (target >= inverse_ || elapsed >= remaining_) {
            inverse_ = target;
            remaining_ = 0;
        } else {
            inverse_ = std::lerp(inverse_, target, static_cast<float>(elapsed / remaining_));
            remaining_ -= elapsed;
        }
        return 1 / inverse_;
    }

private:
    double lastMs_ = 0, remaining_ = 0;
    float inverse_ = 0;
};

inline float AimOpacity(double metres) {
    return static_cast<float>(std::clamp((metres - 0.2) / 0.3, 0.0, 1.0));
}

// How far a game's reticle reaches from its middle, one unit ahead, at that distance, where on a screen it reaches `reach`.
// It keeps its size in the world like something on the wall it is over: drawn at one angle at all distances it looks larger
// the further off it is. Nearer than 2 m it would cover too much, and further than 12 m it could not be made out.
inline float ReticleReach(float reach, double metres) {
    return static_cast<float>(reach * 4 / std::clamp(metres, 2.0, 12.0));
}

struct AimLimits {
    float left = 0, right = 0;
};

// The last rendered body direction excludes headset motion. With no previous
// direction, start facing the game's aim. Y is up in Unity, Z in Unreal.
inline Quat Level(const Quat& q, std::size_t up, AimLimits limits = {}, const Vec& previous = {}) {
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
    float yaw = std::atan2(sideways, ahead);
    if (std::hypot(previous[along], previous[aside]) > 1e-3f) {
        const float body = std::atan2(previous[aside], previous[along]);
        const float delta = std::remainder(yaw - body, 2 * std::numbers::pi_v<float>);
        const float offset = std::clamp(delta, limits.left, limits.right);
        yaw = delta == offset ? body : yaw - offset;
    }
    const float half = yaw / 2;
    Quat level{0, 0, 0, std::cos(half)};
    level[up] = std::sin(half);
    return level;
}

// What the player stands on or rides, which turns them with it: the way their body faces turns as much.
class Ground {
public:
    // `heading` once the body `id` is turned to `now`, from where it was in the call before. 0 is no body. One that was
    // not under the player in the call before turns nothing yet.
    Vec Turn(const Vec& heading, std::int64_t id, const Quat& now) {
        const bool same = id != 0 && id == id_;
        const Quat back{-was_[0], -was_[1], -was_[2], was_[3]};
        id_ = id;
        was_ = now;
        return same ? Turned(now, Turned(back, heading)) : heading;
    }

private:
    std::int64_t id_ = 0;
    Quat was_{};
};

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
constexpr float kHudWidth = 2.8f, kHudDistance = 2;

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
