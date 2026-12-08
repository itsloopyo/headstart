// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// The arithmetic of the lean's block query, apart from the game so it can be
// tested: where the lean goes in Bedrock's world, which block cells it can
// touch, and how far the eye gets before it comes within the standoff of a
// block's collision box.
//
// Bedrock's world: metres, X east, Y up, Z south. The shared frame the pose
// applier asks in: X forward, Y right, Z up of the clean view, centimetres.
namespace uht::bedrock::lean {

struct Box {
    float min[3];
    float max[3];
};

// What getCollisionShape returns for a block with nothing to collide with is
// all zeros; a snow layer too thin to stand on is flat. Neither stops the eye.
inline bool Solid(const Box& b) {
    return b.max[0] > b.min[0] && b.max[1] > b.min[1] && b.max[2] > b.min[2];
}

// The clean view's right and up in the world, from its forward (the aim). Right
// is level, since the camera does not roll; facing south (+Z), right is west.
// False when the aim is straight up or down, where right is not defined.
inline bool ViewBasis(const float forward[3], float right[3], float up[3]) {
    const float rx = -forward[2], rz = forward[0];
    const float length = std::sqrt(rx * rx + rz * rz);
    if (!(length > 1e-4f)) return false;
    right[0] = rx / length, right[1] = 0.0f, right[2] = rz / length;
    up[0] = right[1] * forward[2] - right[2] * forward[1];
    up[1] = right[2] * forward[0] - right[0] * forward[2];
    up[2] = right[0] * forward[1] - right[1] * forward[0];
    return true;
}

// A direction in the shared frame (forward, right, up) as a world direction.
inline void ToWorld(const float shared[3], const float forward[3], const float right[3], const float up[3],
                    float world[3]) {
    for (int i = 0; i < 3; ++i) world[i] = shared[0] * forward[i] + shared[1] * right[i] + shared[2] * up[i];
}

// How far along `dir` (unit) from `start` a point travels before it enters
// `box` grown by `radius` on every side, within `length`; negative when it
// does not. A start already inside the grown box is not stopped by it: the
// player is standing there, so the box is the game's to keep the body out of,
// and stopping the lean at zero would only pin the head.
inline float Entry(const float start[3], const float dir[3], float length, const Box& box, float radius) {
    float enter = 0.0f, leave = length;
    bool inside = true;
    for (int i = 0; i < 3; ++i) {
        const float lo = box.min[i] - radius, hi = box.max[i] + radius;
        if (start[i] < lo || start[i] > hi) inside = false;
        if (std::fabs(dir[i]) < 1e-8f) {
            if (start[i] < lo || start[i] > hi) return -1.0f;
            continue;
        }
        float t0 = (lo - start[i]) / dir[i], t1 = (hi - start[i]) / dir[i];
        if (t0 > t1) {
            const float t = t0;
            t0 = t1, t1 = t;
        }
        if (t0 > enter) enter = t0;
        if (t1 < leave) leave = t1;
        if (enter > leave) return -1.0f;
    }
    return inside ? -1.0f : enter;
}

// The block cells a box from `start` along `dir` for `length`, grown by
// `radius`, can touch. A cell's shape can reach past its own cube (a wall or a
// fence stands 1.5 high), so the range reaches one cell further down.
inline void Cells(const float start[3], const float dir[3], float length, float radius, int lo[3], int hi[3]) {
    for (int i = 0; i < 3; ++i) {
        const float end = start[i] + dir[i] * length;
        const float a = (start[i] < end ? start[i] : end) - radius;
        const float b = (start[i] < end ? end : start[i]) + radius;
        lo[i] = static_cast<int>(std::floor(a)) - (i == 1 ? 1 : 0);
        hi[i] = static_cast<int>(std::floor(b));
    }
}

}  // namespace uht::bedrock::lean
