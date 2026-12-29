// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include "view_state.h"

// The crosshair: the game's own HUD tile, hidden while the pose is on and the
// reticle can be drawn in its place on the point the clean aim hits, seen
// through the posed camera.
namespace uht::gamebryo::view::crosshair {

// Shows or hides the HUD's crosshair tile; false when the HUD or the tile
// failed its check and nothing was set. `restoring` checks even after a live
// failure, so a tile the backend hid can still be shown again.
bool SetTileVisible(bool visible, bool restoring = false);

// The HUD's flag that a weapon's scope is over the screen, while one is, or
// null. With it cleared the game draws neither the scope nor the world inside
// it alone.
std::uint8_t* ScopeUp();
// Sets it again, where there is a HUD still.
void PutScopeUp();

// Whether the game would show its crosshair now. Fallout 3's HUD says so in
// its shown flags: up in play and while aiming, down while aiming through a
// scope or with bCrossHair off. New Vegas's shows none while the player aims
// (as the fleet mod's src/d3d9_crosshair.cpp IsPlayerAiming treats it). The
// reticle is drawn where the shot lands exactly while this holds.
bool GameShowsCrosshair();

// In Present, with the frame drawn: the reticle, the aim marker and the game's tile as this frame has them. `layer` is as
// for Draw.
void Show(IDirect3DDevice9* device, IDirect3DSurface9* layer = nullptr);

// In Present, for a frame drawn for a headset, which shows a mark of its own at the aim: hides the game's tile. Show gives
// it back.
void Inside();

// Draws the fleet mod's gold bracket reticle (`hip`) and the shared aim
// marker at `markerOpacity` (0 for none) on `aim`, into the back buffer when
// that is the render target, laid out over the whole back buffer. False when
// this frame has nothing to draw into: the render target is not the back
// buffer, or the device would not begin a scene. `layer` takes it in the back
// buffer's place, where the HUD is a picture of its own of that size.
bool Draw(IDirect3DDevice9* device, const AimPoint& aim, bool hip, float markerOpacity, IDirect3DSurface9* layer = nullptr);

// Reset fails while anything outside the game holds a back buffer or a state
// block; both are made again at the next reticle.
void ReleaseDeviceObjects();

}  // namespace uht::gamebryo::view::crosshair
