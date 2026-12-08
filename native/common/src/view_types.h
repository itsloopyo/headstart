// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The frame every backend hands the shared pose code: centimetres with X
// forward, Y right and Z up; pitch positive up, yaw positive to the right,
// roll about the view. That is Unreal's convention, so the Unreal backend
// converts nothing and every other backend converts once at its own boundary.
namespace uht {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};

struct Rot {
    double pitch = 0, yaw = 0, roll = 0;  // degrees
};

}  // namespace uht
