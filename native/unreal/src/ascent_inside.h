// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <utility>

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

// When the engine's objects are looked through again for the HUD's widgets. A pass that found some is followed by a rest,
// unless a widget is wanted at once: one that was found is gone, or the player went from the mouse to the pad or back.
class Search {
public:
    static constexpr std::uint64_t kRestMs = 3000;
    bool Due(std::uint64_t now) const { return now >= until_; }
    void AtOnce() {
        until_ = 0;
        again_ = true;
    }
    void Ended(std::uint64_t now, bool found) {
        // The pass may have been past the new one's place when it came.
        if (!std::exchange(again_, false) && found) until_ = now + kRestMs;
    }

private:
    std::uint64_t until_ = 0;
    bool again_ = false;
};

// When the build lacks a field or function this needs, the log says so and the HUD stays as the game has it.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every frame of player one: whether they stand inside the game and play, whether a mark in the world shows
// their aim in place of the crosshairs, and whether they are on a pad. The first frame that is not inside gives the HUD
// back to the game.
void Update(bool inside, bool marked, bool gamepad);

}  // namespace uht::ascent::inside
