// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_cover12.h"

namespace uht::re {

const char HudCover12::kPixel[] = R"(
    // What glows adds to the white, so the difference is taken before either is cut off at 1.
    float3 c = max(first.Load(int3(at.xy, 0)).rgb, 0), white = saturate(second.Load(int3(at.xy, 0)).rgb - c);
    c = saturate(c);
    // The engine's texture has the least of its bits in blue.
    float cover = 1 - (white.r + white.g) / 2;
    // The levels are for the colour itself, before the cover. What glows has more of it than its cover.
    float whole = max(cover, max(c.r, max(c.g, c.b)));
    return float4(whole > 0 ? Encode(Decode(OnScreen(c / whole)) * whole) : 0, cover);
)";

ID3D12Resource* HudCover12::Take(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& onBlack, const Picture& onWhite, const ScreenLevels& levels) {
    const D3D12_RESOURCE_DESC desc = onBlack.texture->GetDesc();
    return pass_.Draw(device, queue, onBlack, onWhite, static_cast<UINT>(desc.Width), desc.Height, levels, false);
}

}  // namespace uht::re
