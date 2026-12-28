// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The two passes of AMD's FSR 1 over one eye. upscale.rs puts ffx_a.h before this, and ffx_fsr1.h in the place of the line below.

Texture2D<float4> from : register(t0);
SamplerState edge : register(s0);
RWTexture2D<unorm float4> to : register(u0);

cbuffer Passes : register(b0) {
    uint4 con0, con1, con2, con3;
    // How large the eye is made, and where it begins in the picture of both.
    uint2 size, at;
    uint4 sharp;
};

// The game's picture is as a monitor shows it, which is the curve both passes want, and is read as it stands.
float4 FsrEasuRF(float2 p) { return from.GatherRed(edge, p); }
float4 FsrEasuGF(float2 p) { return from.GatherGreen(edge, p); }
float4 FsrEasuBF(float2 p) { return from.GatherBlue(edge, p); }

float4 FsrRcasLoadF(int2 p) { return from.Load(int3(clamp(p, 0, int2(size) - 1), 0)); }
void FsrRcasInputF(inout float r, inout float g, inout float b) {}

//#ffx_fsr1.h

[numthreads(8, 8, 1)]
void Easu(uint3 id : SV_DispatchThreadID) {
    float3 c;
    FsrEasuF(c, id.xy, con0, con1, con2, con3);
    if (all(id.xy < size)) to[id.xy] = float4(c, 1);
}

[numthreads(8, 8, 1)]
void Rcas(uint3 id : SV_DispatchThreadID) {
    float3 c;
    FsrRcasF(c.r, c.g, c.b, id.xy, sharp);
    // The next eye begins where this one ends.
    if (all(id.xy < size)) to[id.xy + at] = float4(c, 1);
}
