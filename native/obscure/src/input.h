// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

// The game's own reading of its pads, as its last poll left it, and the raw
// mouse for a player on the keyboard when the game has no mouse of its own.
namespace uht::obscure::input {

struct Stick {
    double x = 0;  // -1..1, right
    double y = 0;  // -1..1, up
};

// The right stick of the pad player `player` (0 or 1) plays with, past the
// game's dead zone; nothing when that player is not in the game or plays on the keyboard.
std::optional<Stick> RightStick(int player);

struct Counts {
    double x = 0;  // right
    double y = 0;  // down
};

// Once every level draw, before MouseMove: takes what the raw mouse moved
// since the last call, and keeps it for this frame unless `drop`. Starts
// reading the raw mouse the first time a player is on the keyboard while the
// game has no mouse; when it cannot be started that is logged and not tried
// again.
void TakeMouse(bool drop);

// How far the mouse moved this frame, for a player on the keyboard: between
// the game's last two reads of its own mouse, or by the raw mouse taken this
// frame when the game has none. Nothing for a player on a pad, or when the
// game's last read of its mouse failed.
std::optional<Counts> MouseMove(int player);

// In first person, the mouse buttons and wheel press the game's own actions
// for the player on the keyboard: the left button its action (which fires
// while aiming), the right button aim, the wheel and the middle button change
// target, X the action as well, and the side buttons change character. Out
// of first person the game reads its controls alone. Hooks the input's update
// of the bound axes; the backend thread, once, after view::Install.
void InstallButtons();

// What player `player` looks round with: "a pad's right stick", "the game's
// mouse (DirectInput)", "the mouse (raw input)", or why none.
const char* LooksWith(int player);

}  // namespace uht::obscure::input
