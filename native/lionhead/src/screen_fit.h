// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

namespace uht::lionhead::screen {

// The game's bars leave a cinematic a picture 9/16 as high as the screen is
// wide. On a screen wider than that the bars come out negative and the game
// puts the subtitles that sit on them below the screen.
inline constexpr float kBarShare = 0.5625f;

// Dragging turns the camera by 800 / width for each pixel. The view's pixels
// to a degree grow with the height, not the width.
inline constexpr float kDrag = 800;

inline float BarShare(int width, int height) { return std::min(kBarShare, static_cast<float>(height) / static_cast<float>(width)); }

// Display modes are whole pixels, so two of one shape can differ a little (1366 x 768).
inline bool SameShape(int width, int height, int asWidth, int asHeight) {
    const double shape = static_cast<double>(width) / height, as = static_cast<double>(asWidth) / asHeight;
    return std::abs(shape / as - 1) < 0.01;
}

// How many times wider than the game's own the view is on a screen of
// `width` x `height`, to be as high as on the player's chosen mode. A chosen
// mode wider than 16:9 is drawn as high as 16:9.
inline double WideOf(int chosenWidth, int chosenHeight, int width, int height) {
    const double chosen = std::min(static_cast<double>(chosenWidth) / chosenHeight, 16.0 / 9.0);
    return std::max(1.0, static_cast<double>(width) / height / chosen);
}

// A horizontal FOV in radians, `wide` times as wide on the screen.
inline float WidenFov(float horizontal, double wide) { return static_cast<float>(2 * std::atan(std::tan(horizontal / 2.0) * wide)); }

// A place to draw a picture, narrowed about its middle to the picture's shape
// where it is wider than that.
inline void FitAcross(int pictureWidth, int pictureHeight, int& x, int& width, int height) {
    const int fit = static_cast<int>(std::lround(static_cast<double>(height) * pictureWidth / pictureHeight));
    if (fit <= 0 || fit >= width) return;
    x += (width - fit) / 2;
    width = fit;
}

// A left and right edge brought in about their middle to 1 / `wide` of their width.
inline void Narrow(int& left, int& right, double wide) {
    const int width = right - left, kept = static_cast<int>(std::lround(width / wide));
    left += (width - kept) / 2;
    right = left + kept;
}

// A point laid out from the far edge by the screen's width, as far from it as on a screen `wide` times narrower.
inline float TowardsEdge(float at, int edge, double wide) { return static_cast<float>(edge - (edge - at) / wide); }

}  // namespace uht::lionhead::screen
