// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include "discovery.h"
#include <cameraunlock/unreal/split_layout.h>
#include <cameraunlock/unreal/ue_reflection.h>

// Player one's health and ammo panel (PlayerHUD_C) in couch co-op. The game
// sets every player's panel side by side in the bottom right corner of its one
// picture, so once the screen is split they are all in another player's view.
// While it is split, player one's goes to the bottom left of their own part.
namespace uht::ascent::ammo {

namespace cu = ::cameraunlock::unreal;

struct Point {
    float x = 0, y = 0;
};

// What the layout has, in the units of the grid the panels are in, from its
// top left corner.
struct Layout {
    Point window;  // the top left corner of the widget that covers the window
    Point windowSize;
    Point gridSize;
    Point panelSize;
    int column = 0;  // of player one's panel in the grid
};

// How far to move player one's panel from where the game has it: as far from
// the left edge of `part` as the grid is from the right edge of the window, and
// as far above the bottom of `part` as it is above the window's. Nothing
// before the widgets are laid out.
inline std::optional<Point> MoveTo(const Layout& l, const cu::split::Part& part) {
    if (!(l.windowSize.x > 0 && l.windowSize.y > 0 && l.gridSize.x > 0 && l.panelSize.x > 0)) return std::nullopt;
    const double margin = l.window.x + l.windowSize.x - l.gridSize.x;
    const double from = l.column * l.panelSize.x;
    return Point{static_cast<float>(l.window.x + part.x * l.windowSize.x + margin - from),
                 static_cast<float>((part.y + part.h - 1.0) * l.windowSize.y)};
}

// Moves smaller than this are not written.
inline constexpr float kMoved = 0.5f;

inline bool Same(Point a, Point b) { return std::fabs(a.x - b.x) < kMoved && std::fabs(a.y - b.y) < kMoved; }

// The panel's render translation: the game's own, and what was written over it.
struct Held {
    bool held = false;
    Point game, ours;
};

// One frame: what to write over the translation `now`, if anything. A value the
// game wrote while the panel was moved is its own from then on.
inline std::optional<Point> Step(Held& h, const std::optional<Point>& by, Point now) {
    if (!by) {
        const bool write = h.held && Same(now, h.ours) && !Same(now, h.game);
        const Point game = h.game;
        h = {};
        return write ? std::optional<Point>(game) : std::nullopt;
    }
    if (!h.held || !Same(now, h.ours)) h.game = now;
    h.held = true;
    h.ours = {h.game.x + by->x, h.game.y + by->y};
    return Same(now, h.ours) ? std::nullopt : std::optional<Point>(h.ours);
}

// When the build lacks something this needs, the log says so and the panel
// stays where the game has it.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every new frame of player one: their controller, and the part
// of the window their view is in (nothing when it is not known).
void Update(std::uintptr_t controller, const std::optional<cu::split::Part>& part);

}  // namespace uht::ascent::ammo
