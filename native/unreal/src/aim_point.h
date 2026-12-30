// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"
#include "profile.h"
#include "view_scene.h"

// The point a game projects its own crosshair from ([aim_point]). One that is a fixed way out along the aim is on the
// shot's line from the clean eye alone: from a head that leans, only the point the shot stops at is on the shot. A game
// may have one function for both, with a parameter that says whether it traces.
// It is not always straight ahead of the camera either: High on Life's Kenny shoots a degree below that. So the mark that
// stands in for the crosshair in a headset goes to the same point.
namespace uht::aim_point {

namespace cu = ::cameraunlock::unreal;

// Where the function's parameters are in the block of a call.
struct Block {
    std::size_t traced = 0;       // the bool's byte
    std::uint8_t mask = 1;
    std::size_t point = 0, bytes = 0;  // what it answers with
};

// After a call of the function: one of the `player`'s that did not trace is answered with what `trace` puts at the
// place it is given. A call that did, as every shot's is, keeps its answer.
template <class Player, class Trace>
void Answer(const Block& b, std::uint8_t* params, Player player, Trace trace) {
    if ((params[b.traced] & b.mask) || !player()) return;
    trace(params + b.point);
}

// The weapon part that the game last asked for the crosshair's point, once a frame. With no gun out the game does not ask,
// and there is no such point.
class Asker {
public:
    void Note(std::uintptr_t component, std::int32_t index, std::uint64_t nowMs) { component_ = component, index_ = index, atMs_ = nowMs; }
    // Nothing when nobody has asked since the last Take, or lately, or what asked is gone.
    template <class Live>
    std::uintptr_t Take(std::uint64_t nowMs, Live live) {
        const std::uintptr_t c = std::exchange(component_, 0);
        return c && nowMs - atMs_ < kLatelyMs && live(c, index_) ? c : 0;
    }

private:
    static constexpr std::uint64_t kLatelyMs = 250;
    std::uint64_t atMs_ = 0;
    std::uintptr_t component_ = 0;
    std::int32_t index_ = 0;
};

// Where a shot stops, or the end of the game's own trace where that `met` nothing.
struct Shot {
    cu::FVector at;
    bool met = false;
};

// The way from the clean eye to where a shot stops, and how far it is, in cm. `meets` says how far off the world is that
// way, for a shot at what is beyond the game's trace. Nothing where the eye is against what is shot at.
struct Way {
    cu::FVector dir;
    double along = 0;
};
template <class Meets>
std::optional<Way> WayTo(const cu::FVector& clean, const Shot& shot, Meets meets) {
    const cu::FVector to{shot.at.X - clean.X, shot.at.Y - clean.Y, shot.at.Z - clean.Z};
    const double along = std::hypot(to.X, to.Y, to.Z);
    if (!(along > 1)) return std::nullopt;
    const cu::FVector dir{to.X / along, to.Y / along, to.Z / along};
    return Way{dir, shot.met ? along : meets(dir)};
}

class Traced {
public:
    // Throws when the build has not what `p` names. All must outlive the game.
    Traced(const ue::Discovery& discovery, const cu::Reflection& refl, const view::Scene& scene, const profile::AimPoint& p);

    // Game thread, once a frame: where the shot of the gun the crosshair was last asked for would stop now, player one's.
    std::optional<Shot> Now();

private:
    static void After(std::uintptr_t self, void* params);
    // Whose the weapon is, or below 0.
    int PlayerOf(std::uintptr_t component) const;
    cu::FVector Ask(std::uintptr_t component, bool traced) const;

    const ue::Discovery& d_;
    const view::Scene& scene_;
    const std::string traced_;
    cu::ScriptFunction function_;
    Block block_;
    Asker asker_;
    bool asking_ = false;  // the call is Now's own
    std::ptrdiff_t instigator_ = 0, controller_ = 0;
};

}  // namespace uht::aim_point
