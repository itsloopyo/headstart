// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "torch.h"

#include <cstdint>

#include <cameraunlock/logging/file_log.h>

#include "aim.h"
#include "character.h"
#include "detour.h"
#include "discover.h"
#include "look.h"
#include "pose_applier.h"
#include "view.h"

namespace uht::obscure::torch {
namespace {

namespace log = ::cameraunlock::logging;

using DirectionFn = float*(__fastcall*)(void* item, void* edx, float* out);
using code::U32;

// CItFlashLight, CItFlashLightType2 and CItFlashLightType3 each point their
// beam's spot light along their vtable's direction on every update, and test a
// monster for the stun against that light's cone, so a turned direction turns
// the light and the stun together. All three keep CItWeapon's direction, the
// torch model's Z axis.
DirectionFn g_direction = nullptr;
bool g_logged[character::kPlayers]{};

float* __fastcall Direction(void* item, void* edx, float* out) {
    g_direction(item, edx, out);
    const int player = aim::PlayerOf(U32(reinterpret_cast<std::uintptr_t>(item) + found::Get().items.value->owner));
    if (player < 0) return out;
    // In first person the beam follows the look, not the facing the game walks
    // the character along, which may be to the side or behind.
    const auto l = view::FirstPersonLook(player);
    pose::HeadPose head;
    const bool tracked = view::HeadPose(player, head);
    if (!tracked && !l) return out;
    const V3 base = l ? look::Forward(*l) : Load(out);
    Store(tracked ? Turned(base, head, uht::view::LightMultiplier(), uht::view::WorldSpaceYaw()) : base, out);
    if (!g_logged[player]) {
        g_logged[player] = true;
        log::Line("torch: player %d's flashlight beam was turned to (%.3f %.3f %.3f), %s", player + 1, out[0], out[1], out[2],
                  tracked ? "following the head" : "along the first-person look");
    }
    return out;
}

}  // namespace

void Install(double multiplier) {
    const found::Items& it = *found::Get().items.value;
    // discover.cpp checked that each flashlight keeps CItWeapon's direction.
    g_direction = reinterpret_cast<DirectionFn>(U32(it.flashlights[0] + it.direction));
    detour::PatchVtables(it.flashlights, it.direction, reinterpret_cast<void*>(&Direction), "flashlight");
    log::Line("torch: the flashlights' beam direction (vtable +0x%X of %zu flashlight classes) follows the head at %.2fx",
              static_cast<unsigned>(it.direction), it.flashlights.size(), multiplier);
}

}  // namespace uht::obscure::torch
