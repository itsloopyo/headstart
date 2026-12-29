// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

namespace uht::saber::gs::eyes {

// For anti-aliasing the engine moves each frame's picture by a part of a pixel, from a sequence of numbers between 0 and 1. It takes
// a pixel to be one of the size that the game draws its world at, and its smoothing takes the move to be in pixels of the picture
// that it smooths, which is an eye's.
struct Jitter {
    struct Size {
        int width = 0, height = 0;
    };

    float across = 1, down = 1;  // an eye's pixel, in the game's

    static Jitter For(int gameWidth, int gameHeight, int eyeWidth, int eyeHeight) {
        return {static_cast<float>(gameWidth) / static_cast<float>(eyeWidth), static_cast<float>(gameHeight) / static_cast<float>(eyeHeight)};
    }
    // What the sequence is to say for the picture to move by a part of an eye's pixel.
    float Sequence(float value, bool isDown) const { return 0.5f + (value - 0.5f) * (isDown ? down : across); }
    // What the smoothing is to be told.
    void InEyesPixels(float (&moved)[2]) const { moved[0] /= across, moved[1] /= down; }
};

}  // namespace uht::saber::gs::eyes
