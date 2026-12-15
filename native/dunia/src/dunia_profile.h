// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// A Dunia game's profile. Dunia keeps no reflection a path could name state
// by, so a path names one of the things discovery finds instead: "headlight",
// the player's flashlight, for a [[follow]]; "sights", the byte or bit set
// while the sights are up (the one the camera update reads in Far Cry 5 and 6,
// the one the game sets beside its component's in New Dawn, the one the
// camera tests to place the eye at the ironsight in Far Cry 2, 4 and Primal),
// for [ads]; "player_camera", true while the camera update has run on the
// player's camera lately (in the 32-bit builds the player's first-person
// camera component's update), "player_or_vehicle_camera" (64-bit builds only),
// true for that or while the third-person vehicle, passenger, helicopter or
// mortar camera runs (dunia_vehicle_camera_discovery.h), and "player_weapon"
// (32-bit builds only), true while a player's weapon has run its update
// lately, each for a while_false [[gate]]; and "single_player" (32-bit builds
// only), true while the game's single-player in-game state has run lately,
// for a second while_false [[gate]] that keeps multiplayer, the editor and
// anything not read held; and "pvp_round" (64-bit builds only), true while the
// game is in a round of Arcade PvP, for a second while_true [[gate]] marked pvp,
// which holds too while the state does not read (dunia_state_discovery.h).
// [zoom] base is refused at load with the file named. [collision] and
// [reticle] are read.
namespace uht::dunia::profile {

enum class Path { Headlight, Sights, PlayerCamera, PlayerWeapon, SinglePlayer, PvpRound, PlayerOrVehicleCamera };

struct Profile : uht::profile::Shared<Path> {
    // [collision]: the lean kept out of walls by the camera's own world ray
    // query (dunia_ray_discovery.h), on unless the profile turns it off.
    uht::profile::CollisionShared collision;
    // [reticle]: the game's crosshair moved onto where the shot lands on the
    // head-turned picture, through the weapon's reticle update
    // (dunia_reticle_discovery.h). distance_m is how far the shot is traced.
    std::optional<uht::profile::ReticleShared> reticle;
};

Profile Parse(const std::string& text, const std::string& source);

// The profile in `dir` for `exeName`, or the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::dunia::profile
