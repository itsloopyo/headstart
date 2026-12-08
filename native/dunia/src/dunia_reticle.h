// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "dunia_magma_discovery.h"
#include "dunia_reticle_discovery.h"
#include "dunia_reticle_math.h"

// Moves the game's crosshair onto where the shot lands in the drawn picture.
// The weapon's reticle update keeps the crosshair's place and hands it to the
// HUD only when it has moved past a threshold (dunia_reticle_discovery.h); the
// detour lets it run, then hands the HUD that place moved by where the clean
// aim lands on the head-turned picture, on every call. With no head-turned view
// lately it hands the HUD the weapon's own place, so the crosshair comes back.
namespace uht::duniareticle {

// `distanceCm`: how far down the clean aim the shot is traced, and where the
// mark goes when it hits nothing ([reticle] distance_m).
// The event form (Far Cry Primal): the game sends the HUD the crosshair's
// place only while a script places it. The detour lets the component's update
// run, then, for a component with an owner, sends the event itself with the
// place where the shot's line meets the head-turned picture, as InstallX86
// does for Blood Dragon, the shot taken as far away; with no head-turned view
// lately it sends the middle once, so the crosshair comes back.
// `breakpointOnly`: the game's module takes no inline hooks (Far Cry 4's
// FC64.dll); only the event form can be placed then, by a debug register
// breakpoint on its update's flag test, which moves the crosshair while no
// script places it, and any other form throws.
void Install(const dunia::reticle::Site& site, double distanceCm, bool breakpointOnly);

#if !defined(_WIN64)
// The 32-bit builds (Far Cry 3 Blood Dragon): the HUD keeps the crosshair at
// the middle unless the player's entity is sent the crosshair's place, which
// the weapon's update does itself only while a script places it (turrets, the
// chopper). The detour lets the update run, then, for a player's weapon, sends
// the place where the shot's line meets the head-turned picture: the line
// through the middle of the game's own picture, or through the script's place
// when a script placed it this frame; with no head-turned view
// lately it sends the middle once, so the crosshair comes back. There is no
// trace of the shot in these builds yet, so the shot is taken as far away:
// exact at any distance for the head's rotation, and with a lean off by the
// lean over the distance to what the shot hits (about 1 degree for 15 cm at
// 10 m). The weapon component's update, which runs whether a weapon is in hand
// or not, is watched for PlayerWeaponUpdating; `crosshair` false leaves the
// reticle update alone.
void InstallX86(const dunia::reticle::SiteX86& site, bool crosshair);

// True while a player's weapon component has run its update lately, armed or
// not: in play, not in a menu, a load, the pause screen or a comic
// ("player_weapon" in a profile's [[gate]]).
bool PlayerWeaponUpdating();

// Far Cry 2: the Magma HUD's crosshair (dunia_magma_discovery.h) moved, every
// frame, from where the game puts it to where the shot's line meets the
// head-turned picture, the shot taken as far away as for InstallX86; with no
// head-turned view lately it is left where the game puts it.
void InstallMagmaX86(const dunia::magma::CrosshairX86& site, double distanceCm);

#endif

// Whether a crosshair is installed to be moved, and so wants NoteView and
// NoteProjection.
bool MovesCrosshair();

// The drawn view's horizontal half-angle tangent as its render camera's
// projection says (dunia::reticle::ProjectionTanHalf), nothing for none, and
// the source camera's own field for the log, read after the builder of the
// view NoteView was told of. Every crosshair is placed with it: the source
// camera's field is not the angle drawn.
void NoteProjection(const dunia::reticle::Projection& read, float fovRad);

// The player's view as the game made it and as it is drawn, and the picture's
// width over height. Called once per view the head pose is computed for.
void NoteView(const dunia::reticle::View& clean, const dunia::reticle::View& drawn, float aspect);

}  // namespace uht::duniareticle
