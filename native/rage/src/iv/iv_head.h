// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "iv_discovery.h"

// Niko's head turns with the player's. The follow camera asks the player's IK
// manager each frame to turn the head toward where the camera looks, or ends
// that look (iv_discovery.h FindHeadLook). That call still runs as the game
// wrote it, so every check it makes first still holds. While the head pose
// turns the drawn view off the game's camera and the camera follows the
// player, the look it asks for is pointed along the drawn view, and a frame it
// asks for none the same look is asked for under its id. A look it ends stays
// ended until it asks for one again. Once the view is back on the game's
// camera, a look asked for here is ended with the game's own abort. Runs in
// the follow camera's update.
namespace uht::rage::iv::head {

// `playerPed` is iv_discovery.h FindPlayerPed.
void Install(const HeadLook& look, std::uintptr_t playerPed);

// Max's head turns with the player's. After the ped head look runs for the
// player (iv_discovery.h FindPedLook), and while the head pose turns the drawn
// view off the game's camera, the player's IK manager is asked to look along
// the drawn view, at a priority above that function's own looks. Each look
// lasts a quarter second and is asked for again each frame, so once the view is
// back the last one runs out and the head is the game's again.
void InstallPed(const PedLook& look, std::uintptr_t playerPed);

}  // namespace uht::rage::iv::head
