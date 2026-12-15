// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "discover.h"
#include "fb_math.h"
#include "profile.h"
#include "view_types.h"

// First person: the frame drawn from the local player's head bone, looking
// where the game's camera looks, on a key that swoops between the two. Only the
// render's copy of the view moves (view.h); the camera the game aims and plays
// with stays its own.
namespace uht::frostbite::fp {

// After player::Install. `module` is the exe's load address, `tickCount` where the game counts its simulation's ticks.
// `fades` is where the game's camera-distance fades branch to opaque, or nothing when they were not found: the
// player may then fade from the eye's view while the game's camera is close behind.
void Install(std::uintptr_t module, std::uint32_t tickCount, const std::optional<found::Fades>& fades,
             const profile::FirstPerson& firstPerson);
bool Installed();

// For the view the head pose is computed for, before the pose, in the frame `times` describes: moves `location` and
// `rotation` (the shared frame) to the eye, or along the swoop, and returns true when the frame is not drawn from the
// game's camera. `held` is why the view is given back to the game's camera at once, "" when it is not. Called under the
// view's lock only.
bool Frame(const Camera& clean, const std::optional<FrameTimes>& times, double fovDeg, const std::string& held, Vec3& location, Rot& rotation);

// After the head pose is on `location`, which was `unleaned` before it: on a frame drawn from the eye, the lean's
// part back along the way the head bone faces is taken off, so a lean back stops at the eye instead of going into
// the head; a lean forward or across that facing is left as it is. While the camera flies between the eye and the
// game's camera, as much of that part is taken off as the flight's share at the eye, so neither end jumps. Called
// under the view's lock only.
void KeepOutOfHead(const Vec3& unleaned, Vec3& location);

// How far the last frame was drawn from the eye: 0 from the game's camera, 1 from the eye, the swoop between. 0 where
// first person is not installed. Called under the view's lock only.
double EyeShare();

// Puts the game's camera fades back, for a backend that has stopped drawing. Called under the view's lock.
void Release();

// The first-person key.
void Toggle();

}  // namespace uht::frostbite::fp
