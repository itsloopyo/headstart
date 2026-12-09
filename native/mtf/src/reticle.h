// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "dti.h"
#include "image.h"
#include "profile.h"

// The game's own crosshair on where the shot lands while the head has turned
// the view off the aim ([reticle]).
//
// The HUD lays its crosshair out on a 1280x720 canvas at the centre, the
// clean aim, each frame: each piece a cSprite whose position the HUD writes
// before the engine builds the sprite's transform from it. The backend hooks
// that build: for a crosshair piece it moves the position by where the shot's
// hit falls in the view drawn this frame, less the centre, lets the engine
// build the transform from that, and puts the HUD's position back, so the
// HUD's own sums never see the move. The crosshair goes on the clean aim as
// far out as the shot travels, read from the game's own trace in the object
// of the shooter who aims with this camera (FindTrace, HitDistance; the other
// player's trace is not on this aim). The trace may lag the camera it is
// checked against, so a frame with no distance read keeps the one read last,
// for a moment and only while the crosshair is built every frame; with none
// read or held it goes on the aim far off. On a frame drawn from the clean
// view, or a hit not ahead of the view, the crosshair stays where the HUD put
// it.
//
// A shooter that names its hit ([reticle] hit; Resident Evil 6's uLaserSight,
// whose position is the laser's dot) gives the distance from that point while
// it lies on the clean aim, in place of a trace.
//
// A HUD that lays its crosshair out as cIdParts instead ([reticle] parts;
// Resident Evil 6's uIdScope) writes each part's position as it moves its
// unit and then has the engine build the parts' matrices, which the draw
// takes. The backend hooks that build the same way: for the crosshair's unit
// it moves each part's position, lets the matrices be built, and puts the
// HUD's position back. With [players] each unit moves by the view of the
// player it belongs to.
//
// With [players] and sprites, each sprite moves by the view of the player
// whose cockpit builds it (SplitFit's player), and in a split screen's panel
// by the cockpit's own map of that panel onto its canvas.
namespace uht::mtf::reticle {

// Finds the shooter class and either the sprite transform build and
// cSprite's mName, or the parts unit, cIdParts.mPos and the parts' matrix
// build, and hooks the build. `owner` is the class of the player a parts unit
// belongs to, with [players]; empty without. Throws when one is not found.
void Install(const image::Image& img, const dti::Registry& reg, const profile::Reticle& section, const std::string& owner);

// The crosshair's sprites' registered `field` (cSprite.mIsDisp), read each
// time the HUD builds one, for an [ads] aiming path on the crosshair. After
// Install, for a [reticle] with sprites; throws for parts or a field cSprite
// does not hold.
void WatchShown(const image::Image& img, const dti::Registry& reg, const std::string& field);

// Whether any crosshair sprite the HUD built in the last kUnbuiltMs read
// truthy in the watched field; nothing while the HUD built none in that time.
// With `player` (not 0), only the sprites of that player's cockpit and those
// whose cockpit is not known count. Any thread.
std::optional<bool> Shown(std::uintptr_t player);

}  // namespace uht::mtf::reticle
