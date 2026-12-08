// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "character.h"

// The players' heads on their skinned meshes. The game skins each mesh once
// a frame, before the level is drawn; the Skin detour turns each player's
// neck and head in it, and keeps the live meshes skinned through each
// player's skeleton so a view from that player's eyes can skin them again
// with its own head and neck gathered out of the way. The characters' bones
// must have been found.
namespace uht::obscure::skinning {

// A player's turns for one frame, each a world turn: the head's on the body,
// and in first person the whole body's about its skeleton's origin, so it
// faces the look while the game keeps the facing it walks along.
struct Turns {
    std::optional<::cameraunlock::unreal::FQuat4d> head, body;
};

// Detours the DX9 skin mesh's Skin and its destructor. MinHook initialised
// first; SetTurns and Again only after it.
void Install();

// Each player's turns for the level world `world` (an empty one leaves that
// part as the game has it), and every kept mesh skinned again with them.
void SetTurns(const Turns (&turns)[character::kPlayers], std::uintptr_t world);

// Player `seat`'s meshes skinned again now: with its neck and head at the
// neck's root (and a hand near the head at its elbow) when `collapsed`, and
// turned as SetTurns left them.
void Again(int seat, const character::Pose& body, bool collapsed);

}  // namespace uht::obscure::skinning
