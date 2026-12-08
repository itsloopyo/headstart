// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "mouse_look.h"

#include <algorithm>
#include <cmath>

#include "raw_mouse.h"

namespace uht::mouse_look {
namespace {

// Degrees of turn for each count the mouse reports, as the fleet mod's
// MouseSensitivity 1.
constexpr double kDegreesPerCount = 0.05;

// How far towards the frame edge the cursor rests, as a share of the half
// frame: short of the edge, so the edge of the screen never stops it.
constexpr double kRestLimit = 0.9;

// Where the cursor last rested on a mark, as a share of the half frame.
bool g_haveMark = false;
double g_markX = 0, g_markY = 0;

// While the view has the mouse the cursor is clipped to one pixel at its
// resting point: the mouse would otherwise carry the cursor, and the crosshair
// the game draws at it, off the mark between one frame's rest and the next.
// The view turns by raw counts, which a clipped cursor does not stop.
// `g_gameClip` is the clip the game had, put back when the view lets go.
bool g_pinned = false;
RECT g_gameClip{};

}  // namespace

Turn Take(bool held) {
    // Taken whether or not the view has the mouse, so what it did while a menu
    // was open does not turn the view when the menu closes.
    const raw_mouse::Counts counts = raw_mouse::Take();
    if (!held) {
        LetGo();
        return {};
    }
    // Counts run down the desk towards the player.
    return {counts.x * kDegreesPerCount, -counts.y * kDegreesPerCount};
}

void LetGo() {
    g_haveMark = false;
    if (g_pinned) {
        g_pinned = false;
        ClipCursor(&g_gameClip);
    }
}

void Rest(HWND window, bool valid, double ndcX, double ndcY, double leadPx) {
    RECT client{};
    POINT cursor{};
    if (!window || !GetClientRect(window, &client) || !GetCursorPos(&cursor)) return;
    // With the view pitched steeply the point the shot lands is behind the
    // picture. The crosshair then stays where it last was, at the frame edge it
    // left by, and does not jump to the middle.
    if (valid) {
        g_haveMark = true;
        g_markX = std::clamp(ndcX, -kRestLimit, kRestLimit);
        g_markY = std::clamp(ndcY, -kRestLimit, kRestLimit);
    }
    const double x = g_haveMark ? g_markX : 0.0;
    const double y = g_haveMark ? g_markY : 0.0;
    POINT rest{static_cast<LONG>(std::lround((x + 1.0) * 0.5 * client.right + leadPx)),
               static_cast<LONG>(std::lround((1.0 - y) * 0.5 * client.bottom + leadPx))};
    if (!ClientToScreen(window, &rest)) return;
    if (!g_pinned) g_pinned = GetClipCursor(&g_gameClip) != 0;
    const RECT pin{rest.x, rest.y, rest.x + 1, rest.y + 1};
    ClipCursor(&pin);
    if (cursor.x != rest.x || cursor.y != rest.y) SetCursorPos(rest.x, rest.y);
}

}  // namespace uht::mouse_look
