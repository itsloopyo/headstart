// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

namespace uht::ue3 {

// Mirror's Edge blurs the rim of the picture by how fast Faith runs, which its last step tells from how far the view it
// draws lies from the view it drew before. With two views a frame that is the left eye's for the right one, a few
// centimetres away, and the right eye was seen with next to no blur (2026-12-26).

// What that step keeps from one view to the next: the blur's strength, the speed's smoothed change on each axis, the last
// view's place and one more number, in this order (read in MirrorsEdge.exe, Steam).
using SpeedBlur = std::array<float, 8>;

// Every place in the module's data that code of that step's shape keeps one at: it reads the three numbers of a view's place
// and takes three it has kept from them.
std::vector<std::uintptr_t> FindSpeedBlur(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// One for each eye, by turns in the one place the game has for it. The thread that draws.
class SpeedBlurOfEyes {
public:
    // `kept` lives as long as the game.
    explicit SpeedBlurOfEyes(SpeedBlur* kept) : kept_(kept) {}
    // The left eye's last step is drawn.
    void LeftDone();
    // The frame is.
    void FrameDone();

private:
    SpeedBlur* kept_;
    SpeedBlur left_{}, right_{};
    bool inRight_ = false;
    bool goesOn_ = false;  // the frame before had a right eye too
};

}  // namespace uht::ue3
