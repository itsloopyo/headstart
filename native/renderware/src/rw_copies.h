// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "rw_math.h"
#include "rw_profile.h"
#include "rw_types.h"

// The game's own copies of the camera matrix ([[camera_copy]]), which its
// culling reads: each is turned with the pose while it stands where the
// camera the game made it from stands.
namespace uht::rw::copies {

struct Write {
    Matrix* at = nullptr;
    Matrix before{}, after{};
};

class Poser {
public:
    // Turns each copy that stands at `reference` (the camera frame the game
    // made it from) by `delta`, the posed frame after the inverse of
    // `reference`, and adds what it wrote to `writes`. `camera` names the
    // reference in the log; head yaw and pitch go in it too.
    void Pose(const std::vector<profile::CameraCopy>& copies, const Affine& reference, const Affine& delta, double unitsPerMetre,
              const char* camera, double headYaw, double headPitch, std::vector<Write>& writes);

private:
    // Each copy's last match against the reference, and how many changes of
    // it were logged: the log follows it in play without a line a frame if it
    // flips every frame.
    std::vector<std::optional<bool>> held_;
    std::vector<int> changesLogged_;
    std::vector<bool> loggedUnwritable_;
};

}  // namespace uht::rw::copies
