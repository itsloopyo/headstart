// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "game_math.h"

// What the backend makes of the game's values once the reflection has said
// what type they are: no engine reads, so it runs under the tests.
namespace uht::red::value {

// How a value's bytes read as a number.
enum class Kind { Bool, Signed, Unsigned, Float, Double, Enum, NotANumber };
struct Type {
    Kind kind = Kind::NotANumber;
    std::uint32_t size = 0;
};

// An integer `size` bytes wide (1, 2, 4 or 8), sign-extended.
inline std::int64_t SignExtended(const std::uint8_t* bytes, std::uint32_t size) {
    std::int64_t i = 0;
    std::memcpy(&i, bytes, size);
    if (size < 8) i = (i << (64 - size * 8)) >> (64 - size * 8);
    return i;
}

// The number a value of type `t` holds: a Bool as 0 or 1, an integer, a float
// or an enum (signed, in the enum's own width) as itself. False with `why`
// for anything else.
inline bool Decode(Type t, const std::uint8_t* bytes, double& out, std::string& why) {
    switch (t.kind) {
        case Kind::Bool:
            out = bytes[0] ? 1.0 : 0.0;
            return true;
        case Kind::Signed:
            out = static_cast<double>(SignExtended(bytes, t.size));
            return true;
        case Kind::Unsigned: {
            std::uint64_t u = 0;
            std::memcpy(&u, bytes, t.size);
            out = static_cast<double>(u);
            return true;
        }
        case Kind::Float: {
            float f;
            std::memcpy(&f, bytes, 4);
            out = f;
            return true;
        }
        case Kind::Double:
            std::memcpy(&out, bytes, 8);
            return true;
        case Kind::Enum:
            if (t.size != 1 && t.size != 2 && t.size != 4 && t.size != 8) {
                why = "it reads an enum " + std::to_string(t.size) + " bytes wide";
                return false;
            }
            out = static_cast<double>(SignExtended(bytes, t.size));
            return true;
        case Kind::NotANumber:
            break;
    }
    why = "it reads a value of a type that is not a number";
    return false;
}

// The FOV the first-person camera draws at, in degrees, from its FOV setting
// (`fovDeg`, the vertical one) and the magnification it draws the world at:
// the zoom override's when there is one to read (`worldMagnification` above
// 0), else its plain `zoom`, never under 1. 0 for a setting no camera has.
// Aiming draws the world at the override's magnification, not the zoom
// alone: zoom read 1.0000 with the sights up on the M2038 Tactician while the
// override put the world at 1.1999 (2.5, Wellsprings, session s2).
inline double DrawnFovDeg(float fovDeg, double worldMagnification, float zoom) {
    if (!(fovDeg > 1 && fovDeg < 179)) return 0.0;
    double world = worldMagnification > 0 ? worldMagnification : zoom;
    if (!(world >= 1)) world = 1;
    return 2.0 * std::atan(std::tan(fovDeg * kPi / 360.0) / world) * 180.0 / kPi;
}

}  // namespace uht::red::value
