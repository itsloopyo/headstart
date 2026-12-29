// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "two_pictures12.h"

namespace uht::re {

// The bars the engine puts over and under a picture that is wider for its height than the screen, as Resident Evil 3 does below 16:9.
Bars BarsFor(UINT64 width, UINT height, UINT64 screenWidth, UINT screenHeight);
// What is at `y` of the picture, as a share of its height, as a share of the picture with its bars.
float UnderBars(float y, UINT height, const Bars& bars);

// Two pictures of one size, each drawn by the engine as a whole texture and in linear light, put side by side into the one
// that is shown, as the engine's last pass would have put them on the screen. The presenting thread only.
class EyePair12 {
public:
    using Picture = TwoPictures12::Picture;
    static constexpr D3D12_RESOURCE_STATES kState = TwoPictures12::kState;

    // Draws both on `queue` and leaves them stereo::kNoScene, as a frame that is not drawn into them has to be found.
    // Good until the next call. Throws std::runtime_error when Direct3D refuses a step.
    ID3D12Resource* Join(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& left, const Picture& right, const ScreenLevels& levels = {},
                         const Bars& bars = {});

private:
    TwoPictures12 pass_{kPixel, "the two eyes"};
    static const char kPixel[];
};

}  // namespace uht::re
