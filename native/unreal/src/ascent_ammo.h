// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "ascent_split_hud.h"

// Each player's health and ammo panel (PlayerHUD_C) in couch co-op. The game
// sets them all side by side in the bottom right corner of its one picture, so
// once the screen is split they are all in the last player's view. While it is
// split, each goes to the bottom outside corner of its own player's part.
namespace uht::ascent::ammo {

namespace cu = ::cameraunlock::unreal;

// What the layout has, in the units of the grid the panels are in, from its
// top left corner.
struct Layout {
    split_hud::Rect window;  // the widget that covers the window
    split_hud::Point gridSize;
    split_hud::Point panelSize;
    int column = 0;   // of the player's panel in the grid's last row
    int columns = 0;  // of the grid, each as wide as its widest panel
};

// How far to move a panel from where the game has it, at the right of its
// column (a downed player's panel is narrower than the others): as far from the outside
// edge of `part` as the grid is from the right edge of the window, and as far
// above the bottom of `part` as it is above the window's.
inline std::optional<split_hud::Change> MoveTo(const Layout& l, const cu::split::Part& part) {
    if (l.columns <= l.column) return std::nullopt;
    const float right = l.gridSize.x * static_cast<float>(l.column + 1) / static_cast<float>(l.columns);
    const split_hud::Rect panel{{right - l.panelSize.x, l.gridSize.y - l.panelSize.y}, l.panelSize};
    const split_hud::Point margin{l.window.at.x + l.window.size.x - l.gridSize.x, l.window.at.y + l.window.size.y - l.gridSize.y};
    return split_hud::PlaceIn(panel, l.window, part, split_hud::Outside(part), split_hud::Down::Bottom, margin, 1);
}

// When the build lacks something this needs, the log says so and the panels
// stay where the game has them. After split_hud::Install.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every new frame of a player: their controller, and the part of
// the window their view is in (nothing when it is not known).
void Update(int player, std::uintptr_t controller, const std::optional<cu::split::Part>& part);

// Game thread: the player's view is no longer drawn.
void Release(int player);

}  // namespace uht::ascent::ammo
