// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "discovery.h"
#include <cameraunlock/unreal/split_layout.h>
#include <cameraunlock/unreal/ue_reflection.h>

// The Ascent's couch co-op in first person. The game shows every local player
// through one shared camera over their midpoint, and the engine draws only
// player one's view while the screen is not split, so a second player in
// first person would never be seen. While a player is in first person with
// two or more local players the engine's split screen is on, one part of the
// window for each player's own view, and the shared camera's capsule that
// holds the players within its picture lets them through. Both go back to the
// game's own once nobody is in first person.
namespace uht::ascent::coop {

namespace cu = ::cameraunlock::unreal;

// A player whose view the engine has not settled in this many of player one's
// frames is not on the screen: the engine asks for no view of a player the
// screen has no part for (the player left, or the screen is whole again).
// Counted in frames, so a long frame is not a player gone.
inline constexpr std::uint64_t kGoneFrames = 2;

// Throws when the build lacks a class, field or function this needs.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every new frame of every player once its view is settled:
// `drawn` says it is drawn from the eye.
void Settled(int player, std::uintptr_t controller, bool drawn);

// Player one's settled frames so far, counted by Settled: the engine draws
// player one's view on every frame of play, and every other player's after it
// while the screen is split. Game thread.
std::uint64_t PlayerOneFrames();

// How many local players the game instance of `controller`'s world lists; 0
// when it does not read. Game thread.
std::int32_t LocalPlayers(std::uintptr_t controller);

// The part of the window `player`'s view is drawn in now; the whole window
// when the screen is not split, and nothing when the game's layout is not one
// the engine has. Game thread.
std::optional<cu::split::Part> PartOf(int player, std::uintptr_t controller);

}  // namespace uht::ascent::coop
