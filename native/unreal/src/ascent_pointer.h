// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>

// The Ascent's arrow pointer (WB_Cursor_C), the mouse cursor it draws while no
// weapon is out. The steering rests the cursor on the aim, so in first person
// the arrow sits in the middle of the view everywhere combat is not allowed.
// It is hidden there unless the game has something for the player to use, and
// for a player who stands inside the game throughout. The
// crosshair of a drawn weapon is another widget and is not touched.
namespace uht::ascent::pointer {

namespace cu = ::cameraunlock::unreal;

// The render opacity the arrow is kept at, and the game's own to give back.
struct Hidden {
    bool hidden = false;
    float game = 1;
};

// One frame: what to write over the arrow's opacity `now`, if anything. A
// value other than 0 the game wrote while the arrow was hidden is the one it
// gets back; a 0 of the game's cannot be told from ours.
inline std::optional<float> Step(Hidden& h, bool hide, float now) {
    if (hide) {
        if (h.hidden && now == 0) return std::nullopt;
        h = {true, now};
        return 0.0f;
    }
    if (!h.hidden) return std::nullopt;
    const float back = now == 0 ? h.game : now;
    h = {};
    return back == now ? std::nullopt : std::optional<float>(back);
}

// When the build lacks a field or function this needs, the log says so and the
// arrow stays on screen.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every frame player one's view is drawn from the eye of `pawn`, or a mark in the world shows their aim. With the
// player `inside` the game it is hidden throughout: where it would be on the HUD's panel is not where they aim.
void Update(std::uintptr_t pawn, bool inside);

// Game thread, every other frame of player one: the arrow is the game's again, for its menus and its own camera.
void Release();

}  // namespace uht::ascent::pointer
