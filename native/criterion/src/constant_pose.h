// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstring>

#include "profile.h"
#include "projection.h"

// The head pose on a [[camera_constant]], a 4x4 a shader takes the camera in
// whole (projection.h, "The other passes of the city"), with no device state:
// view.cpp decides when one is posed and logs what this gives.
namespace uht::criterion::constant_pose {

// The city's main camera this frame: the scales and depth constants the
// packed uploads voted for (projection::MainCamera), and this frame's own
// scales where its first readable main view block gave them.
struct MainView {
    double sx, sy, a, b;
    bool frameScalesSet;
    double frameSx, frameSy;
};

enum class Result {
    kPosed,
    // into_clip or from_clip, and the matrix is no perspective camera's.
    kNotCamera,
    // A camera's, but its scales are not the main view's.
    kOtherCamera,
    // The pose could not be put into clip space (a projection or Q that
    // cannot be inverted).
    kUnposable,
};

// `raw` (as the game set it, in `cc`'s layout) read as a row-vector matrix
// into `m`, and with kPosed, `m` posed with the head transform `h`
// (row-vector, view to head, as projection::PackedHead gives it): M * Q for
// into_clip, Q^-1 * M for from_clip and from_main_clip, Q the head in the
// main view's clip space. With any other result `m` holds the matrix as read.
inline Result Pose(const float raw[projection::kFloats], const profile::CameraConstant& cc, const float h[projection::kFloats],
                   const MainView& main, double m[projection::kFloats]) {
    using Maps = profile::CameraConstant::Maps;
    double q[projection::kFloats];
    projection::AsRows(raw, cc.layout, m);
    if (cc.maps == Maps::kIntoClip || cc.maps == Maps::kFromClip) {
        // The camera's own matrix: the constant itself into clip, its inverse
        // out of clip. Only the main view's camera takes the pose.
        double camM[projection::kFloats];
        bool camera = cc.maps == Maps::kIntoClip;
        if (camera) std::memcpy(camM, m, sizeof camM);
        else camera = projection::Invert(m, camM);
        double sx = 0, sy = 0, a = 0, b = 0;
        camera = camera && projection::IntoClipShape(camM, sx, sy, a, b);
        if (!camera) return Result::kNotCamera;
        const double tolerance = projection::MainCamera::kScaleTolerance;
        if (!(std::fabs(sx - main.sx) <= tolerance * main.sx && std::fabs(sy - main.sy) <= tolerance * main.sy)) return Result::kOtherCamera;
        if (!projection::ClipPose(h, sx, sy, a, b, q)) return Result::kUnposable;
        if (cc.maps == Maps::kIntoClip) {
            projection::MulD(m, q, m);
        } else {
            double inv[projection::kFloats];
            if (!projection::Invert(q, inv)) return Result::kUnposable;
            projection::MulD(inv, m, m);
        }
        return Result::kPosed;
    }
    // from_main_clip: no camera of its own to check, so it takes the main
    // view's clip space as it is drawn.
    double inv[projection::kFloats];
    const double sx = main.frameScalesSet ? main.frameSx : main.sx;
    const double sy = main.frameScalesSet ? main.frameSy : main.sy;
    if (!projection::ClipPose(h, sx, sy, main.a, main.b, q) || !projection::Invert(q, inv)) return Result::kUnposable;
    projection::MulD(inv, m, m);
    return Result::kPosed;
}

}  // namespace uht::criterion::constant_pose
