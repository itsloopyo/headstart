// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <set>

#include "dti.h"
#include "image.h"
#include "mtf_math.h"
#include "profile.h"

// [first_person.controls]: first person played like a first-person shooter.
//
// The game turns its play camera's sub-camera (the profile's `angles`) by the
// mouse at once, and eases its drawn camera toward where that looks.
// While the frame before was drawn from the eye with nothing holding the
// view, and that sub-camera is the one the play camera is using:
//
// - Right after the play camera's move the camera is put at the eye, looking
//   along those angles with no easing. What reads the camera after that move
//   (the walk, the aim, the shot) reads it there.
// - The view is drawn along the same angles.
// - With turn_body, the body is turned toward the view while it stands.
//
// The rest of the time (a cutscene's camera, a sub-camera of the game's own
// such as an event's) the camera is the game's.
namespace uht::mtf::fps {

// Finds the classes and fields and hooks the play camera's move. Throws
// naming what the game does not have. Where the move is not found in the
// code (fps_find.h), logs why and leaves the controls off, first person
// playing with the game's own. `eye`, `target` and `up` are uCamera's
// fields; `followDti` the [first_person] follow class, the body turned;
// `jointVtables` uModel::Joint's and its subclasses'; `pos` and `quat`
// uCoord's, `quat` 0 without turn_body.
void Install(const image::Image& img, const dti::Registry& reg, const profile::FirstPersonControls& section, std::uint32_t eye,
             std::uint32_t target, std::uint32_t up, std::uintptr_t followDti, const std::set<std::uint32_t>& jointVtables, std::uint32_t pos,
             std::uint32_t quat);

// What the view drew last: the camera it was drawn from when that was from
// the eye with nothing holding it (0 otherwise), the player whose eye it was,
// its skeleton's joints, where the eye joint's world matrix is, and the eye's
// [right, up, ahead] offset in metres. From the camera system's update.
struct Drawn {
    std::uintptr_t camera = 0;
    std::uintptr_t player = 0;
    std::uintptr_t joints = 0;
    std::uintptr_t eyeMatrix = 0;
    std::array<double, 3> offsetM{};
};
void Publish(const Drawn& drawn);

// Whether the camera system's update has the head pose on the camera, from
// just before it goes on until it comes off.
void Posing(bool on);

// The view the controls turn `camera` to, in the shared frame: false while
// the controls are not installed, the play camera is not using the angles'
// sub-camera, or the view was from the eye and the last move did not put the
// camera there.
bool View(std::uintptr_t camera, Rot& rotation);

}  // namespace uht::mtf::fps
