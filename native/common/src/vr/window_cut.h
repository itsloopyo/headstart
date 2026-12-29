// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

namespace uht::vr {

// The middle of an eye's picture `width` x `height`, which shows `shape` times as wide as high, as much of it as has the
// window's own shape. Its pixels are not square.
struct Cut {
    long left = 0, top = 0, right = 0, bottom = 0;
};
inline Cut CutForWindow(long width, long height, double shape) {
    const double window = static_cast<double>(width) / height;
    const long w = shape > window ? std::lround(width * window / shape) : width, h = shape > window ? height : std::lround(height * shape / window);
    const long x = (width - w) / 2, y = (height - h) / 2;
    return {x, y, x + w, y + h};
}

}  // namespace uht::vr
