// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/camera/lean_line_sweep.h>

#include "convention.h"
#include "detour.h"
#include "pose_applier.h"
#include "profile.h"
#include "symbols.h"

// The world query behind the lean clamp in a PDB game: a sphere swept out of
// line casts (core's LineSweepQuery), each cast the game's own line cast that
// the profile's [collision] trace names, called on the thread that computes
// the pose.
namespace uht::pdb::lean {

class Trace {
public:
    // Binds `spec` against `symbols`. Throws, naming the function and the
    // argument, when the function does not take what the profile passes it.
    Trace(const Symbols& symbols, const profile::Trace& spec, double radiusCm, Convention convention, double cmPerUnit);
    Trace(const Trace&) = delete;
    Trace& operator=(const Trace&) = delete;

    uht::view::LeanQuery Query() { return {&cameraunlock::camera::LineSweepTravelQuery, &sweep_}; }

    // What the trace bound to, for the log and the offline check.
    const std::string& Describe() const { return description_; }

    // One line cast in the shared frame (centimetres, X forward, Y right, Z up).
    cameraunlock::camera::LineHit Cast(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                       float lengthCm) const;

private:
    static cameraunlock::camera::LineHit CastThunk(void* self, const cameraunlock::math::Vec3& start,
                                                   const cameraunlock::math::Vec3& direction, float length);

    struct Vector {
        ThreeFloats layout;
        std::uint64_t size = 0;
    };

    detour::Target target_;
    std::vector<profile::Trace::Arg> args_;
    std::vector<std::uint64_t> literals_;
    Vector from_, direction_, to_;
    bool distanceDouble_ = false, returnsDouble_ = false;
    std::optional<Bound> fraction_, normal_;
    ThreeFloats normalLayout_;
    Convention convention_;
    double cmPerUnit_;
    cameraunlock::camera::LineSweep sweep_;
    std::string description_;
};

}  // namespace uht::pdb::lean
