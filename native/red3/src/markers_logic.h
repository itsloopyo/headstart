// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/rendering/world_reprojection.h>

#include "red_math.h"

// What markers.cpp works out, apart from the game.
namespace uht::red3::markers {

// A view: where it is, how it is turned and how high it sees, in degrees.
struct Camera {
    V3 at;
    Euler angles;
    double fovY = 0;
};

// A position as the projection reads the Vector a script hands it: the
// projection multiplies its matrix by all four components, which lands where
// the first three over the fourth do.
inline V3 Whole(double x, double y, double z, double w) { return {x / w, y / w, z / w}; }

// The point the game's own camera sees at the place on the screen where the
// drawn view sees `point`, and as far ahead of it. The game's projection of
// that point is the drawn view's projection of `point`, whatever the
// projection's own conventions are, and a point behind the drawn view comes
// out behind the game's camera.
inline V3 ThroughDrawn(const Camera& clean, const Camera& drawn, const V3& point) {
    namespace ue = ::cameraunlock::unreal;
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const V3& v) { return ue::FVector{v.x, v.y, v.z}; };
    const auto basis = [&](const Euler& angles) {
        const Axes a = AxesOf(angles);
        return rendering::ViewBasis{vec(a.forward), vec(a.right), vec(a.up)};
    };
    const double wider = std::tan(clean.fovY * kDegToRad / 2) / std::tan(drawn.fovY * kDegToRad / 2);
    const ue::FVector p = rendering::ReprojectWorldPoint(vec(point), vec(clean.at), basis(clean.angles), vec(drawn.at), basis(drawn.angles), wider);
    return {p.X, p.Y, p.Z};
}

}  // namespace uht::red3::markers
