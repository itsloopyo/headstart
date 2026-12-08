// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "pose.h"

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

namespace uht::pose {
namespace {
// The shared frame is Unreal's, so core's Unreal maths applies unchanged.
namespace ue = ::cameraunlock::unreal;
}  // namespace

Rot ApplyRotation(const Rot& clean, const HeadPose& p, bool worldSpaceYaw) {
    if (worldSpaceYaw) {
        // Past straight up or down the angles flip the view over; stop just
        // short (subliminal-headtracking src/camera_boundary.cpp:20-41).
        constexpr double kPitchLimit = 89.9;
        // Angles also come as 0 to 360, so 350 is ten degrees down.
        double pitch = std::remainder(clean.pitch, 360.0) + p.pitch;
        pitch = pitch > kPitchLimit ? kPitchLimit : pitch < -kPitchLimit ? -kPitchLimit : pitch;
        return {pitch, clean.yaw + p.yaw, clean.roll - p.roll};
    }
    const ue::FQuat4d base = ue::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    const ue::FQuat4d head = ue::QuatFromEulerDeg(p.pitch, p.yaw, -p.roll);
    const ue::FRotator r = ue::QuatToRotator(ue::QuatMul(base, head));
    return {r.Pitch, r.Yaw, r.Roll};
}

Rot ApplyRotationOnAxes(const Rot& clean, const HeadPose& p, bool worldSpaceYaw) {
    if (!worldSpaceYaw) return ApplyRotation(clean, p, false);
    const ue::FQuat4d yaw = ue::QuatFromEulerDeg(0, p.yaw, 0);
    const ue::FQuat4d base = ue::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    const ue::FQuat4d local = ue::QuatFromEulerDeg(p.pitch, 0, -p.roll);
    const ue::FRotator r = ue::QuatToRotator(ue::QuatMul(ue::QuatMul(yaw, base), local));
    return {r.Pitch, r.Yaw, r.Roll};
}

double HorizonYaw(const Rot& clean) {
    const ue::FVector right = ue::QuatRotateVec(ue::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {0, 1, 0});
    return std::atan2(-right.X, right.Y) * 180.0 / 3.14159265358979323846;
}

Vec3 PositionOffset(const Rot& clean, const HeadPose& p, bool horizon) {
    const ue::FQuat4d q = horizon ? ue::QuatFromEulerDeg(0, clean.yaw, 0)
                                  : ue::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    const ue::FVector fwd = ue::QuatRotateVec(q, {1, 0, 0});
    const ue::FVector right = ue::QuatRotateVec(q, {0, 1, 0});
    const ue::FVector up = ue::QuatRotateVec(q, {0, 0, 1});
    const double surge = -static_cast<double>(p.z) * 100.0;
    const double sway = -static_cast<double>(p.x) * 100.0;
    const double heave = static_cast<double>(p.y) * 100.0;
    return {fwd.X * surge + right.X * sway + up.X * heave, fwd.Y * surge + right.Y * sway + up.Y * heave,
            fwd.Z * surge + right.Z * sway + up.Z * heave};
}

}  // namespace uht::pose
