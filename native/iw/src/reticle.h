// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The crosshair onto where the shot lands. The client game places every
// reticle it draws with one function (discover.h Crosshair), which projects
// the aim through the refdef; the HUD is drawn before the 3D view, while the
// refdef is still clean, so it places them on the clean view. After it, the
// aim it projected is traced through the world from the clean eye, and the
// point it reaches is projected through the drawn view instead.
namespace uht::iw::reticle {

void Install(const found::Crosshair& crosshair, const found::Trace& trace);

// What else the HUD pins to the world (discover.h HudProjection) goes where
// its point falls in the drawn view: the game's own placement, moved by the
// difference between the point's place in the drawn view and in the clean one.
void InstallHud(const found::HudProjection& hud);

#ifndef _WIN64
// The name of the character under the crosshair (discover.h NamePopup) goes
// where the clean view's centre lands on the drawn view. After Install.
void InstallNamePopup(const found::NamePopup& popup);
#endif

}  // namespace uht::iw::reticle
