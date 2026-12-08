// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once
#include "x64/image.h"

namespace uht::saber::gs {

// The camera keeps its FOVs as full angles in degrees; its setters turn one into
// a half angle in radians for the tangent and the arctangent's back into degrees.
inline constexpr float kHalfDegreeInRadians = 0.00872664626f;  // pi / 360
inline constexpr float kRadiansToFullDegrees = 114.591559f;    // 360 / pi

struct TransformContract { unsigned update = 0, initialize = 0; };
struct FovContract {
    unsigned input = 0, output = 0, aspect = 0, update = 0, tangent = 0, arctangent = 0;
    bool horizontal = false;
};
bool InspectTransform(const x64::Image& image, unsigned function, TransformContract& out);
bool InspectFov(const x64::Image& image, unsigned function, FovContract& out);

}
