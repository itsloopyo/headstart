// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "crosshair_offset.h"

#include "view_setup.h"

namespace uht::respawn {
namespace {

constexpr float kOffFrameFrames = 4;

}  // namespace

std::array<float, 2> CrosshairOffset(const FramePose& f, double reachCm, float width, float height) {
    const Vec3 forward = source::Forward(f.cleanAngles);
    const double reach = reachCm / source::kInchToCm;
    const Vec3 aim{f.cleanOrigin.x + forward.x * reach, f.cleanOrigin.y + forward.y * reach, f.cleanOrigin.z + forward.z * reach};
    double px = 0, py = 0;
    if (!source::Project(aim, f.posedOrigin, f.posedAngles, f.fovDeg, static_cast<int>(width), static_cast<int>(height), px, py))
        return {width * kOffFrameFrames, height * kOffFrameFrames};
    return {static_cast<float>(px - width / 2.0), static_cast<float>(py - height / 2.0)};
}

}  // namespace uht::respawn
