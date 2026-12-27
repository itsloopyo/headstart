// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>

// What of The Ascent's HUD is not for a player who stands inside the game, with the HUD on a panel in front of them.
//
// Its crosshairs (WB_Crosshair_Mouse_C, WB_Crosshair_Gamepad_C) are placed in the drawn picture. The panel is no
// picture of what the player sees: a crosshair on it would swing against the head and go along when the panel moves. A
// mark in the world shows where the shot lands, so they are hidden.
//
// Its objective marker (WB_DirectionalWidget_C) shows only while its target is off the screen, at the edge. On the
// panel that is an edge which stands in the room and moves with it, so the marker is let onto its target instead, and is
// hidden while that is off the panel. The radar points to it throughout.
namespace uht::ascent::inside {

namespace cu = ::cameraunlock::unreal;

// One frame of a marker that `hides` while its target is on the screen: what to write there, if anything. `shown` is
// whether it was let onto its target.
inline std::optional<bool> LetOntoTarget(bool& shown, bool inside, bool hides) {
    if (inside && hides) {
        shown = true;
        return false;
    }
    if (inside || !shown) return std::nullopt;
    shown = false;
    return true;
}

// When the build lacks a field or function this needs, the log says so and the HUD stays as the game has it.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every frame of player one: whether they stand inside the game and it is drawn from the eye. The first
// frame that is not gives the HUD back to the game.
void Update(bool inside);

}  // namespace uht::ascent::inside
