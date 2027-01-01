// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2027 itsloopyo

#pragma once

#include "frame.h"
#include "pose_applier.h"
#include "vr/standing.h"

namespace uht::exported {

inline double VerticalDegrees(const vr::View& view, double aspect) {
    double up = 0;
    for (const auto& eye : view.eyes) {
        const auto f = vr::Centred(eye.fov);
        up = std::max({up, double(f.up), std::atan(std::tan(double(f.right)) / aspect)});
    }
    return up / frame::kHalfDegToRad;
}

inline void PlaceHead(const vr::View& v, std::optional<frame::cu::FQuat4d>& body, const Vec3& cleanLocation,
                      const Rot& cleanRotation, uht::view::LeanQuery query, Vec3& location, Rot& rotation) {
    namespace cu = frame::cu;
    body = headset::Base({cleanRotation.pitch, cleanRotation.yaw, cleanRotation.roll}, vr::AimLimitsOf(v), body);
    const cu::FVector eye{cleanLocation.x, cleanLocation.y, cleanLocation.z};
    const auto stop = [query](const cu::FVector& from, const cu::FVector& way) {
        const double length = std::hypot(way.X, way.Y, way.Z);
        if (!query.query || !length) return way;
        const auto hit = query.query(query.context, {float(from.X), float(from.Y), float(from.Z)},
                                     {float(way.X / length), float(way.Y / length), float(way.Z / length)},
                                     float(length + headset::kEyeAsideCm));
        if (!hit.queried || !hit.blocked) return way;
        const double scale = std::clamp((hit.distance - headset::kEyeAsideCm) / length, 0.0, 1.0);
        return cu::FVector{way.X * scale, way.Y * scale, way.Z * scale};
    };
    const auto lean = headset::FromClean(eye, headset::Rise(v, *body, 100), headset::Lean(v, *body, 100), stop, stop);
    const auto head = headset::Head(v, *body, eye, lean);
    const auto angles = cu::QuatToRotator(head.turn);
    rotation = {angles.Pitch, angles.Yaw, angles.Roll};
    location = {head.at.X, head.at.Y, head.at.Z};
}

// Chrome's camera columns are OpenXR's right, up and back, in metres.
inline void PlaceEye(const float (&head)[12], const vr::Pose& eye, float* world, float* view) {
    const auto& q = eye.turn;
    for (int col = 0; col < 4; ++col) {
        vr::Vec v{eye.at[0], eye.at[1], eye.at[2]};
        if (col < 3) {
            vr::Vec axis{};
            axis[col] = 1;
            v = vr::Turned({q[0], q[1], q[2], q[3]}, axis);
        }
        for (int row = 0; row < 3; ++row) {
            const float* r = head + 4 * row;
            world[4 * row + col] = r[0] * v[0] + r[1] * v[1] + r[2] * v[2] + (col == 3 ? r[3] : 0);
        }
    }
    for (int row = 0; row < 3; ++row) {
        float* r = view + 4 * row;
        for (int col = 0; col < 3; ++col) r[col] = world[4 * col + row];
        r[3] = -(r[0] * world[3] + r[1] * world[7] + r[2] * world[11]);
    }
}

}  // namespace uht::exported
