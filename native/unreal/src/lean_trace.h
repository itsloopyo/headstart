// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// The world query behind the lean clamp: a sphere swept with the engine's own
// KismetSystemLibrary::SphereTraceSingle, through ProcessEvent with every
// parameter found by name. The pawn is the world context and bIgnoreSelf
// leaves it out, so the player's own body never blocks.
// After rv-there-yet-headtracking src/RVThereYetHeadTracking/lean_trace.cpp:74-275
// and what-remains-of-edith-finch-headtracking src/lean_trace.cpp:96-131.
// With [collision] line_function the lean and the aim are a line through the
// game's own reflected line check instead, held off what it hits as UE3's is
// (ue3_lean.h).
namespace uht::lean {

namespace cu = ::cameraunlock::unreal;

// How far along the line from `start` to `end` the game's hit point `at` lies,
// held to the line; nothing when it is not finite or lies more than 1 cm off
// either end. 1 cm, not UE3's 0.01: at map coordinates of 80000 cm and more
// (the GTA Trilogy's) one float step is near 0.01 cm, so rounding alone could
// put a hit past it.
inline std::optional<double> AlongLine(const cameraunlock::unreal::FVector& start, const cameraunlock::unreal::FVector& end,
                                       const cameraunlock::unreal::FVector& at) {
    const double dx = end.X - start.X, dy = end.Y - start.Y, dz = end.Z - start.Z;
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double along = length > 0 ? ((at.X - start.X) * dx + (at.Y - start.Y) * dy + (at.Z - start.Z) * dz) / length : 0;
    if (!std::isfinite(along) || along < -1.0 || along > length + 1.0) return std::nullopt;
    return std::clamp(along, 0.0, length);
}

class Trace {
public:
    // Throws when the build has no sphere trace or its hit result lacks a field,
    // or the profile's line_function is not loaded or lacks a parameter it names.
    Trace(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Collision& settings);

    // Game thread, before the clamp runs: who is leaning, and from where. The
    // eye is kept here in full precision, since the clamp hands its query floats.
    // The actors the pawn owns (its weapon, a tablet, a torch) are left out of
    // every trace too, through Actor.Children a few levels down: the player's
    // own gear must not stop the lean or catch the aim
    // (system-shock-headtracking src/lean_trace.cpp:186-199,
    // ready-or-not-headtracking src/lean_trace.cpp:306-331).
    // `lineOn` is what the line_function is called on, 0 when it reads none
    // (then nothing is queried); unused without one. `further` is how many cm
    // more than the profile's radius the lean is held off what it meets.
    void Set(std::uintptr_t pawn, const cameraunlock::unreal::FVector& eye, std::uintptr_t lineOn, double further = 0);

    // Where a line from `start` to `end` first hits the world, ignoring the
    // pawn last given to Set (with line_function, what the game's check tests
    // is what line_true turns on); nothing when it hits nothing. Game thread.
    std::optional<cameraunlock::unreal::FVector> Line(const cameraunlock::unreal::FVector& start,
                                                      const cameraunlock::unreal::FVector& end);

    // A cameraunlock::camera::LeanQueryFn; `self` is the Trace.
    static cameraunlock::camera::LeanObstruction Query(void* self, const cameraunlock::math::Vec3& start,
                                                       const cameraunlock::math::Vec3& direction, float maxDistance);

private:
    struct Hit {
        bool blocked = false;
        bool inside = false;
        double distance = 0;
    };
    // What the game's line check met from `start` to `end`: queried false
    // when it has nothing to run on or reported a hit off the line.
    struct GameCast {
        bool queried = false;
        bool hit = false;
        double along = 0;  // the hit's distance along the line
        cameraunlock::unreal::FVector at{}, normal{};
    };
    GameCast GameLine(const cameraunlock::unreal::FVector& start, const cameraunlock::unreal::FVector& end);
    Hit Sweep(const cameraunlock::math::Vec3& direction, double length, double radius);
    cameraunlock::unreal::FVector HitLocation(const cu::ScriptFunction::Frame& f) const;
    void SetIgnored(cu::ScriptFunction::Frame& f) const;

    cu::ScriptFunction sweep_;
    cu::ScriptFunction line_;
    cu::ScriptFunction game_;  // the profile's line_function; unset without one
    const cu::Reflection* refl_ = nullptr;
    std::uintptr_t lineClass_ = 0;  // the class line_function belongs to
    std::uintptr_t lineOn_ = 0;
    bool wrongClassLogged_ = false;
    bool lineOnLogged_ = false;
    bool offLineLogged_ = false;
    std::uintptr_t library_ = 0;
    profile::Collision settings_;
    std::size_t real_ = 4;
    std::int32_t locationAt_ = 0;
    std::int32_t penetratingByte_ = 0;
    std::uint8_t penetratingMask_ = 0;
    std::int32_t children_ = -1;  // Actor.Children; -1 where it is not reflected
    std::vector<std::uintptr_t> ignored_;
    std::uintptr_t pawn_ = 0;
    cameraunlock::unreal::FVector eye_{};
    double further_ = 0;
};

}  // namespace uht::lean
