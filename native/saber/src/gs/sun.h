// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace uht::saber::gs::eyes {

// What the engine keeps to cast shadows: for each view a count of lights and then the lights, each of a kind. It works out how the
// sun stands, its axes and its place, for the first view alone.
struct SunShape {
    unsigned count = 0, viewSize = 0;            // of the first view, and from one to the next
    unsigned first = 0, lightSize = 0, kind = 0;  // the first view's first light, from one to the next, and what each is
    unsigned place = 0;                          // in a light: three floats. Its axes are at the start of it.
};
constexpr int kSun = 1;
constexpr std::size_t kSunAxes = 0x40, kSunPlace = 3 * sizeof(float);

inline std::uint8_t* SunOf(std::uint8_t* shadows, const SunShape& shape, int view) {
    int count;
    std::memcpy(&count, shadows + shape.count + std::size_t{shape.viewSize} * view, sizeof count);
    for (int k = 0; k < count; ++k) {
        std::uint8_t* const light = shadows + shape.first + std::size_t{shape.viewSize} * view + std::size_t{shape.lightSize} * k;
        int kind;
        std::memcpy(&kind, light + shape.kind, sizeof kind);
        if (kind == kSun) return light;
    }
    return nullptr;
}

// The sun stands the same for the second view.
inline bool ShareSun(std::uint8_t* shadows, const SunShape& shape) {
    const std::uint8_t* const from = SunOf(shadows, shape, 0);
    std::uint8_t* const to = SunOf(shadows, shape, 1);
    if (!from || !to) return false;
    std::memcpy(to, from, kSunAxes);
    std::memcpy(to + shape.place, from + shape.place, kSunPlace);
    return true;
}

}  // namespace uht::saber::gs::eyes
