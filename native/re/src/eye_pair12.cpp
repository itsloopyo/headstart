// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_pair12.h"

#include <algorithm>
#include <cmath>

namespace uht::re {

const char EyePair12::kPixel[] = R"(
    uint wide, tall;
    first.GetDimensions(wide, tall);
    int2 p = int2(at.xy) - int2(0, barTop);
    // stereo::kEyesCleared stays what it is, for a frame without a scene to be known by. It is shown black, so the bars are it too.
    if (p.y < 0 || p.y >= int(tall)) return float4(0, 1.0 / 255, 0, 0);
    float4 c = p.x < int(wide) ? first.Load(int3(p, 0)) : second.Load(int3(p - int2(wide, 0), 0));
    if (c.a == 0 && all(abs(c.rgb - float3(0, 1.0 / 255, 0)) < 1e-5)) return c;
    return float4(OnScreen(c.rgb), 1);
)";

Bars BarsFor(UINT64 width, UINT height, UINT64 screenWidth, UINT screenHeight) {
    const double whole = std::round(static_cast<double>(width) * screenHeight / static_cast<double>(screenWidth));
    const double both = std::clamp(whole - height, 0.0, static_cast<double>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION - height));
    return {static_cast<float>(std::floor(both / 2)), static_cast<float>(both)};
}

float UnderBars(float y, UINT height, const Bars& bars) { return (bars.top + y * height) / (height + bars.both); }

ID3D12Resource* EyePair12::Join(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& left, const Picture& right, const ScreenLevels& levels,
                                 const Bars& bars) {
    const D3D12_RESOURCE_DESC one = left.texture->GetDesc();
    return pass_.Draw(device, queue, left, right, static_cast<UINT>(one.Width) * 2, one.Height + static_cast<UINT>(bars.both), levels, true, bars);
}

}  // namespace uht::re
