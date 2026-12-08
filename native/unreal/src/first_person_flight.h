// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "swoop.h"
#include "ue_frame.h"

// The first-person eye's place and the camera's flight (the swoop) between the
// game's camera and the eye, shared by the UE4/5 and UE3 paths so the flight's
// length and easing are in one place.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

// The eye `offsetM` (right, up, forward in metres) from `bone`, laid on `yaw`.
inline cu::FVector EyeAt(const cu::FVector& bone, double yaw, const std::array<double, 3>& offsetM) {
    const double c = std::cos(yaw * kDegToRad), s = std::sin(yaw * kDegToRad);
    const double right = offsetM[0] * 100.0, up = offsetM[1] * 100.0, forward = offsetM[2] * 100.0;
    return {bone.X + forward * c - right * s, bone.Y + forward * s + right * c, bone.Z + up};
}

// The same offset laid on a view pitched by `pitch` as well, so up and forward
// tip with it: in a car climbing a ramp, the eye stays above the seat rather
// than sinking toward the wheel.
inline cu::FVector EyeAt(const cu::FVector& bone, double pitch, double yaw, const std::array<double, 3>& offsetM) {
    const double cp = std::cos(pitch * kDegToRad), sp = std::sin(pitch * kDegToRad);
    const double cy = std::cos(yaw * kDegToRad), sy = std::sin(yaw * kDegToRad);
    const double right = offsetM[0] * 100.0, up = offsetM[1] * 100.0, forward = offsetM[2] * 100.0;
    return {bone.X + forward * cp * cy - right * sy - up * sp * cy,
            bone.Y + forward * cp * sy + right * cy - up * sp * sy,
            bone.Z + forward * sp + up * cp};
}

// The flight's length and its cap a frame are the
// shared swoop's (native/common/src/swoop.h), so every backend
// flies the same way.
constexpr double kFlightSeconds = flight::kFlightSeconds;
constexpr double kFlightMostAFrame = flight::kFlightMostAFrame;

struct Flown {
    cu::FVector location{};
    cu::FRotator rotation{};
    double fov = 0;  // horizontal, degrees
};

// The game's camera (`from`) moved `at` (0 to 1) of the way to the eye (`to`):
// the shared swoop's flight, in Unreal's own types (the shared frame is Unreal's).
// The shared flight blends pitch and roll as numbers, so both are taken to
// -180..180 first: UE4 keeps the controller's look down 10 as pitch 350.
inline Flown Fly(const Flown& from, const Flown& to, double at) {
    const auto in = [](const Flown& f) {
        Rot r = ue_frame::In(f.rotation);
        r.pitch = std::remainder(r.pitch, 360.0);
        r.roll = std::remainder(r.roll, 360.0);
        return flight::Flown{ue_frame::In(f.location), r, f.fov};
    };
    const flight::Flown o = flight::Fly(in(from), in(to), at);
    return {ue_frame::Out(o.location), ue_frame::Out(o.rotation), o.fov};
}

}  // namespace uht::first_person
