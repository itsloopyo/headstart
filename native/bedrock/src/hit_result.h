// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstring>

#include "discovery/hit_layout.h"

namespace uht::bedrock::camera {

// What the level's pick along the clean aim found, read from its HitResult at
// the offsets discovery read off the game's code: where the ray starts (the
// eye), the ray (its direction, scaled by the pick's reach), what it hit, the
// block it hit and where it hit.
enum class AimHit { Something, Nothing, Unreadable };

// The most of a HitResult the mod copies. The decoders read every field's
// offset from a disp8 below 0x80, so no layout's fields run past 0x8B.
constexpr std::size_t kHitBytesMax = 0x100;

// Unreadable when the bytes are not a hit result: no ray, or a hit that is not
// on the ray within 4096 m ahead of the eye. A second guard behind the layout's
// own discovery. Any kind but the miss kind is a hit. `metres` is set only for
// Something.
inline AimHit ReadAimHit(const unsigned char* hitResult, const discovery::HitLayout& layout, float& metres) {
    float start[3], ray[3], position[3];
    int kind;
    std::memcpy(start, hitResult + layout.Start, sizeof(start));
    std::memcpy(ray, hitResult + layout.Ray, sizeof(ray));
    std::memcpy(&kind, hitResult + layout.Kind, sizeof(kind));
    std::memcpy(position, hitResult + layout.Position, sizeof(position));
    const float length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]);
    if (!(length > 0.001f && length < 4096.0f)) {
        return AimHit::Unreadable;
    }
    if (kind == layout.Nothing) {
        return AimHit::Nothing;
    }
    float offset[3];
    float along = 0.0f;
    for (int i = 0; i < 3; ++i) {
        offset[i] = position[i] - start[i];
        along += offset[i] * ray[i] / length;
    }
    float aside = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = offset[i] - along * ray[i] / length;
        aside += d * d;
    }
    if (!std::isfinite(along) || along < 0.0f || along > 4096.0f || !(aside < 0.01f)) {
        return AimHit::Unreadable;
    }
    metres = along;
    return AimHit::Something;
}

}  // namespace uht::bedrock::camera
