// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "dunia_pawn_camera_discovery.h"

// The player's camera update in the 32-bit Dunia builds
// (dunia_pawn_camera_discovery.h), watched for whether the player is in play.
namespace uht::duniapawn {

#if !defined(_WIN64)
// Detours the update: after it runs, the component is asked for its pawn the
// way the update asks; a camera with one is the player's, in play. With
// `sights`, the pawn's sights bit is read there too; the camera must have one.
// Throws when the detour cannot be made.
void InstallX86(const dunia::pawn::CameraX86& camera, bool sights);

// True while the player's camera has run its update on a pawn lately: in play,
// armed or not, and not in a menu, a load, the pause screen or a motion comic
// ("player_camera" in a 32-bit profile's [[gate]]).
bool PlayerCameraUpdating();

// The pawn the player's camera followed at its last update, when that was
// within the last 100 ms and had a pawn, else 0.
std::uintptr_t PlayerPawn();

// Whether the sights were up at the player's camera's last update; false when
// it has not run lately or the sights are not read.
bool SightsUp();

// Detours the single-player game state's per-frame query
// (dunia_pawn_camera_discovery.h SingleX86). Throws when it cannot.
void InstallSinglePlayerX86(const dunia::pawn::SingleX86& single);

// True while a story game's state has run its query lately: false in the
// menus, a load, multiplayer and the editor ("single_player" in a 32-bit
// profile's [[gate]]).
bool SinglePlayerRunning();
#endif

}  // namespace uht::duniapawn
