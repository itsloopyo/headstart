// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"
#include "profile.h"
#include "view_scene.h"

// The point a game projects its own crosshair from ([aim_point]). One that is a fixed way out along the aim is on the
// shot's line from the clean eye alone: from a head that leans, only the point the shot stops at is on the shot. A game
// may have one function for both, with a parameter that says whether it traces.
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

class Traced {
public:
    // Throws when the build has not what `p` names. All must outlive the game.
    Traced(const ue::Discovery& discovery, const cu::Reflection& refl, const view::Scene& scene, const profile::AimPoint& p);

private:
    static void After(std::uintptr_t self, void* params);
    bool OfThePlayer(std::uintptr_t component) const;

    const ue::Discovery& d_;
    const view::Scene& scene_;
    const std::string traced_;
    cu::ScriptFunction function_;
    Block block_;
    std::ptrdiff_t instigator_ = 0, controller_ = 0;
};

}  // namespace uht::aim_point
