// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "two_pictures12.h"

namespace uht::re {

// The HUD with how much it covers, for an engine that draws it into a texture with no alpha. The same HUD drawn once over
// black and once over white tells both: what black leaves is its colour times its cover, and what of the white is
// missing beyond that is the cover. The presenting thread only.
class HudCover12 {
public:
    using Picture = TwoPictures12::Picture;
    static constexpr D3D12_RESOURCE_STATES kState = TwoPictures12::kState;

    // The two, of one size and in linear light. What is answered has the HUD's colour times its cover (HudLayer::linear), and
    // nothing at all in its bars.
    // Good until the next call. Throws std::runtime_error when Direct3D refuses a step.
    ID3D12Resource* Take(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& onBlack, const Picture& onWhite, const ScreenLevels& levels = {},
                         const Bars& bars = {});
    // A HUD with nothing in it.
    ID3D12Resource* Nothing(ID3D12Device* device, ID3D12CommandQueue* queue, UINT width, UINT height) { return pass_.Nothing(device, queue, width, height); }

private:
    TwoPictures12 pass_{kPixel, "the HUD"};
    static const char kPixel[];
};

}  // namespace uht::re
