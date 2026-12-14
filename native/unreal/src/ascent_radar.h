// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include "ascent_split_hud.h"
#include "steering_view.h"
#include <cameraunlock/memory/process_memory.h>

// The radar (WB_Minimap_C) in couch co-op. The game has one, for player one, in
// the top right corner of the window, centred on the middle of the players and
// turned by its shared camera. While the screen is split, every other player is
// given another of the game's own radars; each goes to the top right corner of
// its player's part, is sized to that part, is centred on that player and turns
// with their view.
namespace uht::ascent::radar {

namespace cu = ::cameraunlock::unreal;

// A player's character and view, while the view is drawn from their eyes.
struct View {
    steering::Vec3f centre;
    steering::Rot3f facing;
};

// The radar's size in `part` of the window, of its size in the whole window.
// The part's own share would leave a quarter's radar too small to read, so it
// shrinks by less than the part does.
inline float ScaleFor(const cu::split::Part& part) { return static_cast<float>(std::cbrt(part.w * part.h)); }

// When the build lacks something this needs, the log says so and the game's one
// radar stays as it is. `cameraRotation` is the follow camera's rotation query.
// After split_hud::Install.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
             std::uintptr_t cameraRotation);

// Game thread, every new frame of a player, player one first: their controller,
// their character (0 without one), the part of the window their view is in
// (nothing when it is not known), and their view while it is drawn from the eye.
void Update(int player, std::uintptr_t controller, std::uintptr_t pawn, const std::optional<cu::split::Part>& part, const std::optional<View>& view);

// Game thread: the player's view is no longer drawn.
void Release(int player);

// The follow camera's rotation query, returning to `caller`: whether it is a
// split screen's radar that asks, and the facing it is to turn by (nothing
// where the game's own answer stands).
struct Asked {
    bool byRadar = false;
    std::optional<steering::Rot3f> facing;
};
Asked Rotation(std::uintptr_t caller);

}  // namespace uht::ascent::radar
