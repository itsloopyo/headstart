// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "rw_clip2d.h"
#include "rw_math.h"
#include "rw_types.h"

// The arithmetic of a glow drawn as a sheet standing in the world (rw_glow.h).
namespace uht::rw::glow {

// A sheet through `centre` square to the line from `eye` to it, its sides kept
// level with the world's up. It depends on where the eye is and not on how the
// view is turned, so turning the head neither moves nor tilts it.
struct Sheet {
    V3 centre, right, up;
    double halfWidth = 0, halfHeight = 0;
};
Sheet SheetAt(const V3& eye, const V3& centre, double halfWidth, double halfHeight, const V3& worldUp);

// How a camera's 2D depth comes from a distance ahead of it: scale / distance + shift.
struct Depth {
    double scale = 0, shift = 0;
};

// How much of the sheet, out from its middle, keeps the glow's full colour. It
// fades to nothing over the rest: Manhunt's glow picture is not black at its
// own edges, which drew the sheet's straight sides across the buildings.
inline constexpr double kFull = 0.6;

// The sheet as a triangle list of 2D vertices on a `width` by `height` screen,
// through a camera whose view window is `window`; cut to the screen and to
// `nearest` ahead of the eye. Empty when none of it is in view. The glow is
// added to the picture, so it fades by its colour (ARGB) going to black.
void Project(const Sheet& sheet, const CameraAxes& camera, const V2& window, double nearest, int width, int height, const Depth& depth,
             std::uint32_t colour, std::vector<clip2d::Vertex>& out);

// RwCamera's view matrix (world to fractions of the screen times the distance
// ahead) of a camera at `eye` looking straight at `target`, which lands in the
// middle of the screen whichever way the real camera is turned.
Matrix LookingAt(const V3& eye, const V3& target);

}  // namespace uht::rw::glow
