// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>

#include "discovery.h"
#include "engine_trace.h"
#include "image.h"

// The game's crosshair, put where the clean aim lands once the head has turned
// the view off it, through the GetDrawPosition FindCrosshair finds or the
// Paints FindPaintedCrosshair finds.
namespace uht::source {

// `distanceCm` is how far down the aim the trace for the mark looks.
void InstallCrosshair(Va getDrawPosition, const Image& client, const EngineTrace& trace, double distanceCm);

// The same for a crosshair its Paint centres on the screen size (Portal 2).
void InstallPaintedCrosshair(const PaintedCrosshair& found, const Image& client, const EngineTrace& trace, double distanceCm);

// The same for a crosshair CTargeted::Paint centres on the screen size
// getters (Vampire: The Masquerade - Bloodlines). With `holds` (the profile's
// [game] crosshair names it), a frame it cannot place holds the head pose.
void InstallTargetedCrosshair(const TargetedCrosshair& found, const Image& client, const EngineTrace& trace, double distanceCm, bool holds);

// For a game that draws no crosshair ([reticle] marker): after
// InstallPaintedCrosshair, the full-screen panels' Paints among `found`
// (CHudCrosshair's, CHudWeapon's) also draw the backend's mark where the
// clean aim lands, through the surface `surfaceSelf`'s DrawSetColor and
// DrawFilledRect (`draws`, in vguimatsurface.dll's image `surface`), whenever
// that is off the centre.
void InstallPaintMarker(const PaintedCrosshair& found, void* surfaceSelf, const SurfaceFill& draws, const Image& surface);

// The same as InstallCrosshair for a crosshair the weapon draws straight to
// vgui's surface from CHudCrosshair::Paint `paint` (Black Mesa): for the
// length of that Paint the surface's coordinate draws (`draws`, slots of the
// surface `surfaceSelf`'s vtable, in vguimatsurface.dll's image `surface`) are
// moved by the mark's offset from the centre, so the mark keeps its size.
void InstallSurfaceCrosshair(Va paint, const SurfaceDraws& draws, void* surfaceSelf, const Image& surface, const Image& client,
                             const EngineTrace& trace, double distanceCm);

// With the player inside the game the mark in each eye is where the shot goes, and the Paints draw nothing. Portal's and
// Portal 2's reticle says which portals stand, so its pieces are drawn at the middle of the screen then, with `round`
// called with true before each and with false after. It is not drawn where the first answers false.
void InsideReticle(std::function<bool(bool begins)> round);

// Once every Install the backend asked for has gone in: until then each hooked
// draw leaves the crosshair where the game puts it.
void CrosshairsLive();

}  // namespace uht::source
