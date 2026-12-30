// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <algorithm>
#include <cmath>

// The mouse in a window that shows a larger picture scaled to it, as the game's does in a headset. The game asks Windows
// where the mouse is in the window, and takes the answer for a place in its picture.
namespace uht::red::pointer {

// `at` of an area of `from` as the same place in one of `to`. A minimised window has no area, and leaves it as it is.
inline POINT Fit(POINT at, SIZE from, SIZE to) {
    if (from.cx <= 0 || from.cy <= 0) return at;
    return {std::lround(static_cast<double>(at.x) * to.cx / from.cx), std::lround(static_cast<double>(at.y) * to.cy / from.cy)};
}

// The same for a place that the mouse is put at: one in the picture stays inside the window, where rounding would have its
// last pixels just outside.
inline POINT FitInside(POINT at, SIZE from, SIZE to) {
    POINT there = Fit(at, from, to);
    if (at.x < from.cx && to.cx > 0) there.x = (std::min)(there.x, to.cx - 1);
    if (at.y < from.cy && to.cy > 0) there.y = (std::min)(there.y, to.cy - 1);
    return there;
}

// Has the game told of places in its picture. Before the first Picture nothing changes.
void Install();

// How large the picture is that the window shows scaled to it, or nothing where the two are the same size.
void Picture(SIZE size);

// What the game calls once Install is done.
BOOL WINAPI ToPicture(HWND window, LPPOINT at);
BOOL WINAPI ToScreen(HWND window, LPPOINT at);

}  // namespace uht::red::pointer
