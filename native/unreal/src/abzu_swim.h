// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "steering_view.h"

// The swimming of [[module]] unreal.abzu.steering. ABZU's diver swims the way the body points and has no stroke to the
// side or back: the keys turn the body and a button swims it. So the game's own open water step is run on a body that
// points where the keys push, which gives the stroke the game's speed, boost, drag and currents, and the body is then
// put back and turned to the view.
namespace uht::abzu {

namespace cu = ::cameraunlock::unreal;
using steering::Vec3f;

// What the diver's movement keeps of the body, and hands each step a copy of.
struct Body {
    Vec3f velocity;
    Vec3f spin;  // radians a second about the world's axes
    Vec3f centre;
    float unused[3];
    float turn[4];
};
static_assert(sizeof(Body) == 0x40);

// The copy, with what the player's stick or keys push the body to turn by.
struct Before {
    Body body;
    float none, pitch, yaw;
};
static_assert(offsetof(Before, pitch) == 0x44);

inline cu::FQuat4d TurnOf(const Body& b) { return cu::QuatNormalized({b.turn[0], b.turn[1], b.turn[2], b.turn[3]}); }

inline void Turn(Body& b, const cu::FQuat4d& q) {
    b.turn[0] = static_cast<float>(q.X), b.turn[1] = static_cast<float>(q.Y);
    b.turn[2] = static_cast<float>(q.Z), b.turn[3] = static_cast<float>(q.W);
}

// Slower than this the diver drifts, and a boost with no key held goes ahead.
inline constexpr double kDriftSpeed = 100.0;
// Less of the stick than this is a stick at rest.
inline constexpr double kStickRest = 0.1;

class Stroke {
public:
    // Which way the stroke goes, for a view that faces `view` with the keys pushing `right` and `ahead`. With no key
    // held the last stroke's way is kept while the diver still glides along it: the game bends the way a diver moves
    // towards the way the body points.
    cu::FQuat4d Heading(const cu::FQuat4d& view, double right, double ahead, double speed) {
        share_ = std::min(1.0, std::hypot(right, ahead));
        if (share_ > kStickRest) {
            const double aside = std::atan2(right, ahead);
            heading_ = cu::QuatMul(view, {0, 0, std::sin(aside / 2), std::cos(aside / 2)});
        } else {
            share_ = 0;
            if (!gliding_ || speed < kDriftSpeed) heading_ = view;
        }
        gliding_ = true;
        return heading_;
    }

    // How hard the last one was swum, 0 to 1.
    double Share() const { return share_; }

    void LetGo() { *this = {}; }

private:
    cu::FQuat4d heading_{0, 0, 0, 1};
    double share_ = 0;
    bool gliding_ = false;
};

// How quickly the body comes round to the view: most of the way in this long.
inline constexpr double kTurnSeconds = 0.08;

// The body after a step of `seconds`, coming round from `from` to `to`.
inline cu::FQuat4d TurnedTo(const cu::FQuat4d& from, const cu::FQuat4d& to, double seconds) {
    return cu::QuatSlerp(from, to, 1 - std::exp(-std::max(seconds, 0.0) / kTurnSeconds));
}

// How far, in degrees, a body turned `from` has come round the world's up as it turned `to`. In a somersault that is
// nothing, where the yaw of its rotator turns half way round.
inline double CameRound(const cu::FQuat4d& from, const cu::FQuat4d& to) {
    const cu::FQuat4d by = cu::QuatMul(to, cu::QuatInv(from));
    return std::remainder(2 * std::atan2(by.Z, by.W) / steering::kDegToRad, 360.0);
}

// Whether the code in `bytes` reaches fields at every one of `offsets` from a register, which tells the open water
// step from the rest of what its class can do.
inline bool Reaches(const std::vector<std::uint8_t>& bytes, const std::vector<std::int32_t>& offsets) {
    return std::all_of(offsets.begin(), offsets.end(), [&](std::int32_t offset) {
        for (std::size_t i = 1; i + 4 <= bytes.size(); ++i) {
            std::int32_t v;
            std::memcpy(&v, bytes.data() + i, sizeof v);
            // Before the displacement is the byte that says a register and 32 bits follow.
            if (v == offset && (bytes[i - 1] & 0xc0) == 0x80) return true;
        }
        return false;
    });
}

}  // namespace uht::abzu
