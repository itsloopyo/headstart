// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// [head]: the player's own head bone, in the third-person skeleton, turns with
// the tracked head for the frame's draw, so the body seen in third person
// looks where the player looks. It is turned when the pose goes on the world
// camera, with the worlds below it composed again, since the game has updated
// the skeleton by then, and put back at Present as the camera is.
namespace uht::gamebryo::head {

void Install(std::string bone);

// The clean and posed world camera rotations, row-major.
void Turn(const float clean[9], const float posed[9]);

// Puts back what Turn wrote, where the game has not written since.
void Restore();

}  // namespace uht::gamebryo::head
