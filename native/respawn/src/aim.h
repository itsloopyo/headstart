// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <utility>

#include "discovery.h"
#include "eyes_math.h"
#include "view_setup.h"

// What the player aims at and how far off it is. The game's functions are handed in.
namespace uht::respawn::eyes {

enum class Stops { Eyes, Bullets };  // what a trace stops on: the solid world, or that and people, Titans and all a shot hits
// How much of the way from `start` to `end`, in inches, a box of that half size goes before it is stopped, 0 to 1,
// or kStartsIn for one of the eyes that starts in something.
inline constexpr double kStartsIn = -1;
using Trace = std::function<double(const Vec3& start, const Vec3& end, float half, Stops on)>;

// CONTENTS_PLAYERCLIP is what stops players, which over a ledge is nothing that is seen, and CONTENTS_BULLETCLIP what stops
// bullets. A wall has both and may have none of a mask's others, so a trace without either goes through the world.
inline constexpr std::uint32_t kPlayerClip = 0x10000, kBulletClip = 0x400000;

// Trace, by the game's own two. They take nothing of the game's but what discovery read, so they are called as the game's own
// callers make it. A shot is not stopped by the one who fires it. Without that trace it goes by the solid world.
inline double TraceBy(const AimTraceFound& solid, const std::optional<ShotTraceFound>& shot, const void* shooter, const Vec3& from, const Vec3& to, float half, Stops on) {
    using SolidFn = void(__fastcall*)(const float*, const float*, const float*, const float*, std::uint32_t, void*);
    using ShotFn = void(__fastcall*)(const float*, const float*, const float*, const float*, bool, std::uint32_t, const void*, int, void*);
    const float start[3] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)};
    const float end[3] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z)};
    const float mins[3] = {-half, -half, -half}, maxs[3] = {half, half, half};
    // Larger than the trace_t TraceLine keeps on its stack, and aligned as its vectors are.
    alignas(16) std::uint8_t trace[0x200] = {};
    if (on == Stops::Bullets && shot) reinterpret_cast<ShotFn>(shot->function)(start, end, mins, maxs, false, shot->mask, shooter, 0, trace);
    else reinterpret_cast<SolidFn>(solid.wrapper)(start, end, mins, maxs, (solid.mask & ~kPlayerClip) | kBulletClip, trace);
    // A box that starts in a wall goes all the way, and the trace says so in startsolid. In Source's trace_t the contents, the
    // displacement's flags and allsolid are between that and the fraction (read in Titanfall 2 with a box in a wall, 2026-12-31).
    constexpr std::size_t kStartSolid = 11;
    if (on == Stops::Eyes && trace[solid.fraction + kStartSolid]) return kStartsIn;
    float fraction = 0;
    std::memcpy(&fraction, trace + solid.fraction, sizeof(fraction));
    return fraction;
}

// 200 m: past it a lean's parallax is under a pixel.
inline constexpr double kTraceReachInches = 7874.0;
// A hit nearer than this is the player's own weapon or a surface the eye is in.
inline constexpr double kNearestHitInches = 8.0;

// How far along the aim, in inches, a shot is stopped, or nothing when it is not in reach.
inline std::optional<double> ShotStopsAt(const Trace& trace, const Vec3& eye, const Rot& angles) {
    const double share = trace(eye, Along(eye, angles, kTraceReachInches), 0, Stops::Bullets), reach = share * kTraceReachInches;
    if (!(share < 1) || !(reach > kNearestHitInches)) return std::nullopt;
    return reach;
}

// How far along the aim its mark goes, in inches, from one frame to the next.
class AimReach {
public:
    // In VR what is seen of the mark is set by its distance, so that is traced for every frame, and vr::AimDepth eases it. On a
    // screen it is traced at 15 Hz: at once on something nearer, which may be shot at, and eased to what is further off by the
    // inverse of the distance, which is what the mark moves by.
    double Next(const Trace& trace, const Vec3& eye, const Rot& angles, bool vr, double nowMs) {
        if (!vr && nowMs - tracedAtMs_ < kIntervalMs) return 1 / inverse_;
        const double since = nowMs - std::exchange(tracedAtMs_, nowMs);
        const double to = 1 / ShotStopsAt(trace, eye, angles).value_or(kTraceReachInches);
        if (vr || to >= inverse_ || since > kGapMs) inverse_ = to;
        else inverse_ += (to - inverse_) * (1 - std::exp(-since / kSmoothingMs));
        return 1 / inverse_;
    }

private:
    static constexpr double kIntervalMs = 66, kSmoothingMs = 120, kGapMs = 1000;
    double tracedAtMs_ = -1e9, inverse_ = 1 / kTraceReachInches;
};

// The player the crosshair was last drawn for, and the level it was drawn on.
class DrawnFor {
public:
    void Set(void* player, std::uint64_t level) { player_ = player, level_ = level; }
    void Clear() { player_ = nullptr; }
    // Nothing once they are gone: a load leaves the level's serial behind, and a checkpoint loaded again makes a new player on
    // the same level. `live` is the player the game has now, where it can be asked.
    void* Now(std::uint64_t level, const std::optional<void*>& live) const { return level_ == level && (!live || *live == player_) ? player_ : nullptr; }

private:
    void* player_ = nullptr;
    std::uint64_t level_ = 0;
};

}  // namespace uht::respawn::eyes
