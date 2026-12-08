// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

// What first person does to Rico's bones before the game builds his skinning
// palette from them: each bone's model-space matrix is 16 floats, rows right,
// up, forward and the position, as the model keeps them (discover.h Head).
// The model's up is +Y and it faces +Z, the way the character's world matrix
// faces its third row (discover.h Head; the on-foot camera centres its yaw
// limit on atan2 of that row's x and z, the same angle it gives its own look).
namespace uht::avalanche1::body {

// Not 0, which would leave the bones' matrices singular.
constexpr float kHiddenScale = 0.01f;

// Every bone turned about the model's up axis by `angle` radians, so the
// model's +Z goes to (sin, 0, cos): each matrix times D3DXMatrixRotationY.
inline void Turn(float* matrices, std::size_t count, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    for (std::size_t j = 0; j < count; ++j)
        for (int row = 0; row < 4; ++row) {
            float* r = matrices + 16 * j + 4 * row;
            const float x = r[0], z = r[2];
            r[0] = c * x + s * z;
            r[2] = -s * x + c * z;
        }
}

// Marks in `under` the head and every bone below it, of `count` bones. A
// bone's parent comes before it; a parent out of range (the root's) is no
// bone. Nothing is allocated: this runs inside the game's model update.
inline void Under(const std::int32_t* parents, std::size_t count, std::size_t head, bool* under) {
    for (std::size_t j = 0; j < count; ++j) under[j] = false;
    if (head >= count) return;
    under[head] = true;
    for (std::size_t j = head + 1; j < count; ++j) {
        const std::int32_t up = parents[j];
        if (up >= 0 && static_cast<std::size_t>(up) < j && under[static_cast<std::size_t>(up)]) under[j] = true;
    }
}

// The head and the bones below it shrunk to kHiddenScale, the ones below it
// moved onto the head's position, so the face, hair and whatever hangs off
// the head collapse into the neck.
inline void Hide(float* matrices, const bool* under, std::size_t count, std::size_t head) {
    const float* at = matrices + 16 * head + 12;
    const float x = at[0], y = at[1], z = at[2];
    for (std::size_t j = 0; j < count; ++j) {
        if (!under[j]) continue;
        float* m = matrices + 16 * j;
        for (int i = 0; i < 12; ++i) m[i] *= kHiddenScale;
        m[12] = x;
        m[13] = y;
        m[14] = z;
    }
}

// The angle Turn takes to face the model along `forward` (a world direction),
// given the character's world matrix (rows right, up, forward, position); and
// false when `forward` points straight up or down there.
inline bool FacingAngle(const float* world, const float (&forward)[3], float& angle) {
    const double x = forward[0] * world[0] + forward[1] * world[1] + forward[2] * world[2];
    const double z = forward[0] * world[8] + forward[1] * world[9] + forward[2] * world[10];
    if (x * x + z * z < 1e-6) return false;
    angle = static_cast<float>(std::atan2(x, z));
    return true;
}

}  // namespace uht::avalanche1::body
