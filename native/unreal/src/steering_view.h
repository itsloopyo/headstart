// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_fov.h"

// What the modules that steer a game by its [first_person] view share: Unreal
// Engine 4's float vector and rotator as the engine lays them out, the way a
// view faces, and where a world point falls in the picture drawn from it.
namespace uht::steering {

namespace cu = ::cameraunlock::unreal;

struct Vec3f {
    float X, Y, Z;
};
struct Rot3f {
    float Pitch, Yaw, Roll;
};

inline constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
// A point no further than this ahead of the eye is not in the picture.
inline constexpr double kNearestAhead = 1.0;

inline Vec3f ToFloats(const cu::FVector& v) {
    return {static_cast<float>(v.X), static_cast<float>(v.Y), static_cast<float>(v.Z)};
}

// The yaw a character's torso points along, standing with its legs at `legs`
// and aiming at `aim` with the torso turning at most `most` degrees off them.
inline double TorsoYaw(double legs, double aim, double most) {
    return std::remainder(legs + std::clamp(std::remainder(aim - legs, 360.0), -most, most), 360.0);
}

inline cu::FVector Ahead(double pitch, double yaw) {
    return cu::QuatRotateVec(cu::QuatFromEulerDeg(pitch, yaw, 0.0), {1, 0, 0});
}

inline cu::FVector PointAlong(const cu::FVector& from, const cu::FVector& direction, double distance) {
    return {from.X + direction.X * distance, from.Y + direction.Y * distance, from.Z + direction.Z * distance};
}

// Where `point` falls in the picture drawn from `eye` facing `rotation`, -1..1
// across a `width` by `height` view with FOV `fov` measured on `axis`; false
// when it is behind the eye.
inline bool Project(const cu::FVector& point, const cu::FVector& eye, const cu::FRotator& rotation, double fov,
                    ::cameraunlock::camera::FovAxis axis, double width, double height, double& x, double& y) {
    const double tanHalf = std::tan(fov * kDegToRad / 2.0);
    const bool horizontal = axis == ::cameraunlock::camera::FovAxis::Horizontal;
    const double tanX = horizontal ? tanHalf : tanHalf * width / height, tanY = horizontal ? tanHalf * height / width : tanHalf;
    const std::optional<::cameraunlock::rendering::NdcPoint> ndc =
        ::cameraunlock::rendering::ProjectPointToNdc(point, eye, rotation, tanX, tanY, {kNearestAhead, 0});
    if (!ndc) return false;
    x = ndc->x;
    y = ndc->y;
    return true;
}

}  // namespace uht::steering
