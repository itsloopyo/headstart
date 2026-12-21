// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>

#include "pose.h"

// The input device the plugin gives the game, and what each of its inputs holds. The player's
// controls file adds these inputs to the game's own head tracking lines
// (crates/headstart-core/src/scs/controls.rs, which names them the same).
namespace uht::prism3d {

// The game calls it sdk.headstart.
inline constexpr const char* kDeviceName = "headstart";

inline constexpr std::size_t kInputs = 7;
inline constexpr std::array<const char*, kInputs> kInputNames{"on", "yaw", "pitch", "roll", "x", "y", "z"};

struct Inputs {
    bool on = false;
    // yaw, pitch, roll, x, y, z, in kInputNames' order after "on".
    std::array<float, kInputs - 1> axes{};
};

// The game takes a turn in half circles, yaw to the left, pitch up and roll to the left
// positive, and a lean in metres, right, up and back positive. Measured in Euro Truck
// Simulator 2 1.62 on 2026-12-21, one axis at a time: a yaw of 0.5 looks square out of the
// left side of the cab.
inline Inputs ToGame(const pose::HeadPose& p) {
    constexpr float kHalfTurn = 180.0f;
    return {true, {-p.yaw / kHalfTurn, p.pitch / kHalfTurn, p.roll / kHalfTurn, -p.x, p.y, p.z}};
}

}  // namespace uht::prism3d
