// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <numbers>

#include "unity_math.h"

namespace uht::unity {

// `lens` with the same clip distances, looking straight ahead, `field` degrees high and `aspect` times that wide.
inline Matrix4x4 CentredLens(Matrix4x4 lens, float field, float aspect) {
    const float up = 1 / std::tan(field * std::numbers::pi_v<float> / 360);
    lens.At(0, 0) = up / aspect;
    lens.At(1, 1) = up;
    lens.At(0, 2) = lens.At(1, 2) = 0;
    return lens;
}

}  // namespace uht::unity
