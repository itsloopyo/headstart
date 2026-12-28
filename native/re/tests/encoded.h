// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "two_pictures12.h"

// What `linear`, of 255, is on a screen after the engine's last pass, and with that much of it covering.
inline int Encoded(int linear, const uht::re::ScreenLevels& levels = {}, double cover = 1) {
    const auto encode = [](double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055; };
    const double seen = std::pow(encode(linear / 255.0), levels.gamma) * (levels.high - levels.low) + levels.low;
    const double light = seen <= 0.04045 ? seen / 12.92 : std::pow((seen + 0.055) / 1.055, 2.4);
    return static_cast<int>(std::lround(255 * encode(light * cover)));
}
