// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_fxaa_shader.h"

#include <Windows.h>
#include <d3dcompiler.h>

#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::rw::fxaa_shader {
namespace {

// c0: the clip-space shift that puts each pixel's centre on a texel's centre
// under Direct3D 9 (-1/width, 1/height).
constexpr const char* kVertex = R"(
float4 halfPixel : register(c0);
struct Corner { float4 pos : POSITION; float2 uv : TEXCOORD0; };
Corner main(Corner c) {
    c.pos.xy += halfPixel.xy;
    return c;
}
)";

// c0: one pixel in texture coordinates (1/width, 1/height). s0: the scene,
// sampled linearly so that a read half a pixel off a row averages two rows.
constexpr const char* kPixel = R"(
sampler2D scene : register(s0);
float4 pixel : register(c0);

static const float3 kLuma = float3(0.299, 0.587, 0.114);
// Contrast below max(kEdgeMin, kEdge * brightest) is left alone.
static const float kEdge = 0.166;
static const float kEdgeMin = 0.0833;
// How much single-pixel detail is blended away.
static const float kSubpixel = 0.75;
// The search's steps along the edge after the first, in pixels.
static const float kSteps[11] = { 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };

float4 At(float2 uv) { return tex2Dlod(scene, float4(uv, 0, 0)); }
float LumaAt(float2 uv) { return dot(At(uv).rgb, kLuma); }

float4 main(float2 uv : TEXCOORD0) : COLOR {
    float4 centre = At(uv);
    float2 px = pixel.xy;
    float lM = dot(centre.rgb, kLuma);
    float lN = LumaAt(uv + float2(0, -px.y));
    float lS = LumaAt(uv + float2(0, px.y));
    float lW = LumaAt(uv + float2(-px.x, 0));
    float lE = LumaAt(uv + float2(px.x, 0));
    float hi = max(max(max(lN, lS), max(lW, lE)), lM);
    float lo = min(min(min(lN, lS), min(lW, lE)), lM);
    float range = hi - lo;
    [branch] if (range < max(kEdgeMin, hi * kEdge)) return centre;

    float lNW = LumaAt(uv + float2(-px.x, -px.y));
    float lNE = LumaAt(uv + float2(px.x, -px.y));
    float lSW = LumaAt(uv + float2(-px.x, px.y));
    float lSE = LumaAt(uv + float2(px.x, px.y));

    // How sharply the luma changes down the columns (a horizontal edge) and
    // across the rows (a vertical one), the centre weighted twice.
    float acrossRows = abs(lNW + lSW - 2 * lW) + 2 * abs(lN + lS - 2 * lM) + abs(lNE + lSE - 2 * lE);
    float acrossColumns = abs(lNW + lNE - 2 * lN) + 2 * abs(lW + lE - 2 * lM) + abs(lSW + lSE - 2 * lS);
    bool horizontal = acrossRows >= acrossColumns;

    // The neighbour across the edge: the side with the larger change.
    float before = horizontal ? lN : lW;
    float after = horizontal ? lS : lE;
    float toSide = horizontal ? px.y : px.x;
    float gBefore = abs(before - lM);
    float gAfter = abs(after - lM);
    float lEdge;
    if (gBefore >= gAfter) {
        toSide = -toSide;
        lEdge = 0.5 * (before + lM);
    } else {
        lEdge = 0.5 * (after + lM);
    }
    float threshold = 0.25 * max(gBefore, gAfter);

    // Walk both ways along the edge, on the line between the two rows (or
    // columns), until the luma there leaves the edge's average.
    float2 along = horizontal ? float2(px.x, 0) : float2(0, px.y);
    float2 start = uv + (horizontal ? float2(0, 0.5 * toSide) : float2(0.5 * toSide, 0));
    float2 back = start - along;
    float2 ahead = start + along;
    float eBack = LumaAt(back) - lEdge;
    float eAhead = LumaAt(ahead) - lEdge;
    bool backDone = abs(eBack) >= threshold;
    bool aheadDone = abs(eAhead) >= threshold;
    [unroll] for (int i = 0; i < 11; ++i) {
        [branch] if (!backDone) {
            back -= along * kSteps[i];
            eBack = LumaAt(back) - lEdge;
            backDone = abs(eBack) >= threshold;
        }
        [branch] if (!aheadDone) {
            ahead += along * kSteps[i];
            eAhead = LumaAt(ahead) - lEdge;
            aheadDone = abs(eAhead) >= threshold;
        }
    }

    float dBack = horizontal ? start.x - back.x : start.y - back.y;
    float dAhead = horizontal ? ahead.x - start.x : ahead.y - start.y;
    bool backNearer = dBack < dAhead;
    float dNear = min(dBack, dAhead);
    float span = dBack + dAhead;
    float eNear = backNearer ? eBack : eAhead;
    // Blend only when the nearer end turns the way that makes this pixel part
    // of the step: the end's luma and the centre's sit on opposite sides of
    // the edge's average.
    bool centreBelow = lM < lEdge;
    float offset = ((eNear < 0) != centreBelow) ? 0.5 - dNear / span : 0;

    float average = (2 * (lN + lS + lW + lE) + (lNW + lNE + lSW + lSE)) / 12;
    float sub = saturate(abs(average - lM) / range);
    sub = (-2 * sub + 3) * sub * sub;
    offset = max(offset, sub * sub * kSubpixel);

    float2 at = uv + (horizontal ? float2(0, offset * toSide) : float2(offset * toSide, 0));
    return float4(At(at).rgb, centre.a);
}
)";

std::vector<std::uint32_t> Build(const char* source, const char* name, const char* target) {
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), name, nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                  &code, &errors);
    if (FAILED(hr)) {
        const std::string why = errors ? static_cast<const char*>(errors->GetBufferPointer()) : "HRESULT " + std::to_string(hr);
        if (errors) errors->Release();
        throw std::runtime_error(std::string("the FXAA ") + name + " shader did not compile: " + why);
    }
    if (errors) errors->Release();
    std::vector<std::uint32_t> out(code->GetBufferSize() / sizeof(std::uint32_t));
    std::memcpy(out.data(), code->GetBufferPointer(), out.size() * sizeof(std::uint32_t));
    code->Release();
    return out;
}

}  // namespace

Compiled Compile() {
    // Delay-loaded in the backend, so a system without it loses FXAA and not the whole backend.
    if (!LoadLibraryW(L"d3dcompiler_47.dll")) throw std::runtime_error("d3dcompiler_47.dll is not on this system, so FXAA cannot be drawn");
    return {Build(kVertex, "vertex", "vs_3_0"), Build(kPixel, "pixel", "ps_3_0")};
}

}  // namespace uht::rw::fxaa_shader
