// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// The mouse pointer on a display that splits the picture. Windows draws one pointer over the whole
// screen, which on such a display is in one eye alone and away from what it points at, so it is kept
// off the game's window and drawn into each eye instead.
namespace uht::stereo {

// A mouse pointer's picture: BGRA from the top left, its colour already times its alpha.
struct PointerImage {
    int width = 0, height = 0;
    int hotX = 0, hotY = 0;
    std::vector<std::uint32_t> bgra;
};

// Nothing for a pointer the game has destroyed since it was shown. Throws std::runtime_error naming
// what else Windows refused.
std::optional<PointerImage> ImageOf(HCURSOR cursor);

// Where the pointer is over the game's window.
struct PointerNow {
    HCURSOR cursor = nullptr;
    // Its point, in shares of the picture from the top left.
    float x = 0, y = 0;
    // The size of the window's inside, in the pixels the pointer's own size is in.
    int width = 0, height = 0;
};

// The pointer Windows shows over this process's window in front, or nothing: none is shown, another
// program is in front, or it is outside the picture.
std::optional<PointerNow> PointerOver();

// The game draws a pointer of its own into its picture, so from here on Windows' is never over it.
void GameDrawsPointer();

// The pointer as the shader draws it into each eye.
class PointerLayer {
public:
    // Puts it into `box` where one is shown. `set` hands the compositor a new picture.
    void Place(float (&box)[4], const std::optional<PointerNow>& now, const std::function<void(const PointerImage&)>& set);
    // The compositor that had the picture is gone.
    void Forget() { shown_ = nullptr; }

private:
    HCURSOR shown_ = nullptr;
    PointerImage image_;
};

// Whether Windows' own pointer is kept off the game's window from here on. The first call that asks
// for it hooks SetCursor, for which MinHook must be initialised; throws std::runtime_error when that fails.
void KeepPointerOff(bool off);

// Whether the mouse is kept inside the game's window while it is in front, as it must be under a window
// that covers the screen and shows only the game.
void KeepPointerIn(bool in);

}  // namespace uht::stereo
