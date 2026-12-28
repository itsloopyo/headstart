// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_pair12.h"

namespace uht::re {

const char EyePair12::kPixel[] = R"(
    uint wide, tall;
    first.GetDimensions(wide, tall);
    int2 p = int2(at.xy);
    float4 c = p.x < int(wide) ? first.Load(int3(p, 0)) : second.Load(int3(p - int2(wide, 0), 0));
    // stereo::kEyesCleared stays what it is, for a frame without a scene to be known by.
    if (c.a == 0 && all(abs(c.rgb - float3(0, 1.0 / 255, 0)) < 1e-5)) return c;
    return float4(OnScreen(c.rgb), 1);
)";

ID3D12Resource* EyePair12::Join(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& left, const Picture& right, const ScreenLevels& levels) {
    const D3D12_RESOURCE_DESC one = left.texture->GetDesc();
    return pass_.Draw(device, queue, left, right, static_cast<UINT>(one.Width) * 2, one.Height, levels, true);
}

}  // namespace uht::re
