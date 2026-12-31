// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "profile.h"
#include "rtti.h"

// The game's state as the profile names it, read once a frame on the main
// thread (the frame tick) and handed to the camera hook, which may run
// elsewhere.
namespace uht::red::game {

// Takes the profile's gates and aiming paths.
void Init(const profile::Profile& profile);

// The frame tick: reads the player and every path. Main thread only.
void Tick();

// Holds the pose off for the rest of the run, for a read that broke.
void Stop(const std::string& why);

// Why the pose is held off this frame, empty when it applies. Any thread.
std::string Held();
// Whether the sights are up this frame. Any thread.
bool Aiming();

// The FOV the first-person camera draws at this frame, its FOV setting over
// its zoom, in degrees; 0 when there is none to read. Any thread.
double Fov();

// The magnification the first-person camera draws the world and the held
// weapon at this frame (see weapon_view.h), both 1 at the hip; 0 when there is
// no camera to read. Main thread only.
struct Zoom {
    double world = 0, weapon = 0;
    // Why the zooms cannot be read in this build, empty when they can. Lives
    // for the session.
    std::string_view missing;
};
Zoom CameraZoom();

// Whether the frame tick found the player seated in a vehicle's first person
// (the profile's [collision] seated_when and seated_unless). Main thread only.
bool Seated();
// Whether every seated_when path read true, the vehicle's chase camera
// included. Main thread only.
bool Mounted();
// Whether the player stands or walks, by the profile's [vr] eye_raise_unless, and is in no vehicle. It asks the game, so it is
// for a headset. False when the game cannot say. Main thread only.
bool Stands();

// The local player, or empty when there is none. Main thread only.
rtti::Handle LocalPlayer();

// Whether this is the thread the frame tick runs on.
bool OnMainThread();

// A line cast through the game's spatial queries, from and to world points in
// metres (REDengine's axes), against the collision groups given: Hit with the
// nearest hit point, Miss, or Unavailable while the game has no
// spatial queries (between sessions). Main thread only; throws when the query
// cannot be made.
enum class Cast { Hit, Miss, Unavailable };
enum class Against {
    // What the lean stays out of: the profile's [collision] groups, or its
    // seated_groups while the frame tick found the player seated.
    Lean,
    // Walls and props alone: where a shot lands for the crosshair, as the
    // fleet mod casts it (its modules/builtin_crosshair.lua _raycastStatic),
    // so a cast from a car's seat does not stop on the car.
    Shot,
};
Cast Raycast(const float from[3], const float to[3], Against against, float hit[3]);
// How many metres off the first thing is that a shot along the line stops on, for the mark in a headset, or nothing: the mark
// is seen from eyes that are not on the shot's line, so it is off whatever is aimed at unless it is as far away. Main thread
// only; throws when the query cannot be made.
std::optional<double> MarkCast(const float from[3], const float to[3]);

}  // namespace uht::red::game
