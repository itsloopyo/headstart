// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_cover12.h"

namespace uht::re {

const char HudCover12::kPixel[] = R"(
    int2 p = int2(at.xy) - int2(0, barTop);
    // Past the texture both read as black, which is all cover.
    uint wide, tall;
    first.GetDimensions(wide, tall);
    if (p.y < 0 || p.y >= int(tall)) return 0;
    // What glows adds to the white, so the difference is taken before either is cut off at 1.
    float3 c = max(first.Load(int3(p, 0)).rgb, 0), white = saturate(second.Load(int3(p, 0)).rgb - c);
    c = saturate(c);
    // The engine's texture has the least of its bits in blue.
    float cover = 1 - (white.r + white.g) / 2;
    // The levels are for the colour itself, before the cover. What glows has more of it than its cover.
    float whole = max(cover, max(c.r, max(c.g, c.b)));
    float3 colour = whole > 0 ? c / whole : 0;
    // The engine puts the levels on the scene and the HUD once they are one picture. Here the scene has them already, and what
    // is let through of it would come out too dark at a gamma below 1: most of all under black, where this is right within a few levels.
    float covers = 1 - pow(1 - cover, lerp(gamma, 1, Encode(max(colour.r, max(colour.g, colour.b))).r));
    whole += covers - cover;
    return float4(whole > 0 ? Encode(Decode(OnScreen(colour)) * whole) : 0, covers);
)";

ID3D12Resource* HudCover12::Take(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& onBlack, const Picture& onWhite, const ScreenLevels& levels,
                                 const Bars& bars) {
    const D3D12_RESOURCE_DESC desc = onBlack.texture->GetDesc();
    return pass_.Draw(device, queue, onBlack, onWhite, static_cast<UINT>(desc.Width), desc.Height + static_cast<UINT>(bars.both), levels, false, bars);
}

}  // namespace uht::re
