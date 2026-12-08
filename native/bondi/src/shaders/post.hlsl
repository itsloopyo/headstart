// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The backend's own post-processing, drawn over the game's finished scene before
// its bloom, depth of field, FXAA and HUD.

cbuffer Params : register(b0) {
    float2 gPixel;          // 1 / target size
    float2 gScale;          // projection x and y scales
    float gNear;
    float gFar;
    float gAoRadius;        // metres
    float gAoStrength;      // 0 off
    float gAoFadeStart;     // metres
    float gAoFadeEnd;       // metres
    float gSharpening;      // 0 off
    float gVibrance;
    float gContrast;
    float3 gPad;
};

Texture2D<float> gDepth : register(t0);
Texture2D<float4> gColour : register(t1);
Texture2D<float> gAo : register(t2);
SamplerState gPoint : register(s0);
SamplerState gLinear : register(s1);

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOut VSFullscreen(uint id : SV_VertexID) {
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

// The game's depth runs 0 at the near plane to 1 at the far plane.
float LinearDepth(float d) { return gNear * gFar / (gFar - d * (gFar - gNear)); }

float3 ViewPos(float2 uv, float z) {
    float2 ndc = uv * float2(2, -2) + float2(-1, 1);
    return float3(ndc.x * z / gScale.x, ndc.y * z / gScale.y, z);
}

float3 ViewPosAt(float2 uv) { return ViewPos(uv, LinearDepth(gDepth.SampleLevel(gPoint, uv, 0))); }

float InterleavedNoise(float2 pixel) { return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715)))); }

static const int kAoSamples = 12;

float PSAmbientOcclusion(VsOut i) : SV_Target {
    float raw = gDepth.SampleLevel(gPoint, i.uv, 0);
    if (raw >= 0.999999) return 1;
    float3 p = ViewPos(i.uv, LinearDepth(raw));
    if (p.z > gAoFadeEnd) return 1;

    // The normal from the nearer neighbour on each axis, so an edge does not
    // borrow the slope of the surface behind it.
    float3 px1 = ViewPosAt(i.uv + float2(gPixel.x, 0)) - p;
    float3 px0 = p - ViewPosAt(i.uv - float2(gPixel.x, 0));
    float3 py1 = ViewPosAt(i.uv + float2(0, gPixel.y)) - p;
    float3 py0 = p - ViewPosAt(i.uv - float2(0, gPixel.y));
    float3 dx = abs(px1.z) < abs(px0.z) ? px1 : px0;
    float3 dy = abs(py1.z) < abs(py0.z) ? py1 : py0;
    float3 n = normalize(cross(dx, dy));

    float radiusUv = gAoRadius * gScale.x * 0.5 / p.z;
    float angle = InterleavedNoise(i.pos.xy) * 6.2831853;
    float jitter = InterleavedNoise(i.pos.yx + 17.0);
    float occlusion = 0;
    [unroll] for (int s = 0; s < kAoSamples; ++s) {
        float a = angle + s * 2.3999632;
        float r = radiusUv * sqrt((s + jitter) / kAoSamples);
        float2 uv = i.uv + float2(cos(a), sin(a)) * r * float2(1, gScale.y / gScale.x);
        if (any(uv < 0) || any(uv > 1)) continue;
        float3 v = ViewPosAt(uv) - p;
        float d2 = dot(v, v);
        float falloff = saturate(1 - d2 / (gAoRadius * gAoRadius));
        // How far above the surface's horizon the sample sits, less a margin so a
        // flat surface read through depth precision does not darken itself.
        occlusion += saturate(dot(v, n) * rsqrt(d2 + 1e-6) - 0.15) * falloff;
    }
    occlusion = saturate(occlusion * 2.0 / kAoSamples);
    float fade = saturate((gAoFadeEnd - p.z) / (gAoFadeEnd - gAoFadeStart));
    return 1 - occlusion * fade;
}

// A depth-aware blur over the occlusion, one axis per pass.
float Blur(float2 uv, float2 axis) {
    float z = LinearDepth(gDepth.SampleLevel(gPoint, uv, 0));
    float sum = 0, weight = 0;
    [unroll] for (int k = -4; k <= 4; ++k) {
        float2 t = uv + axis * k;
        float tz = LinearDepth(gDepth.SampleLevel(gPoint, t, 0));
        float w = exp(-k * k / 8.0) * saturate(1 - abs(tz - z) / (0.05 * z));
        sum += gAo.SampleLevel(gPoint, t, 0) * w;
        weight += w;
    }
    return sum / max(weight, 1e-4);
}

float PSBlurH(VsOut i) : SV_Target { return Blur(i.uv, float2(gPixel.x, 0)); }
float PSBlurV(VsOut i) : SV_Target { return Blur(i.uv, float2(0, gPixel.y)); }

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float4 PSComposite(VsOut i) : SV_Target {
    // The game's later passes may read the alpha, so it goes through as it was.
    float4 src = gColour.SampleLevel(gPoint, i.uv, 0);
    float3 c = src.rgb;

    // Contrast-adaptive sharpening: a cross of neighbours, held back where the
    // local contrast is already high so edges do not ring.
    if (gSharpening > 0) {
        float3 n = gColour.SampleLevel(gPoint, i.uv - float2(0, gPixel.y), 0).rgb;
        float3 s = gColour.SampleLevel(gPoint, i.uv + float2(0, gPixel.y), 0).rgb;
        float3 w = gColour.SampleLevel(gPoint, i.uv - float2(gPixel.x, 0), 0).rgb;
        float3 e = gColour.SampleLevel(gPoint, i.uv + float2(gPixel.x, 0), 0).rgb;
        float3 lo = min(c, min(min(n, s), min(w, e)));
        float3 hi = max(c, max(max(n, s), max(w, e)));
        float3 amp = sqrt(saturate(min(lo, 1 - hi) / max(hi, 1e-4)));
        float3 k = -amp * lerp(0.125, 0.2, gSharpening);
        c = saturate((c + (n + s + w + e) * k) / (1 + 4 * k));
    }

    if (gAoStrength > 0) c *= lerp(1, gAo.SampleLevel(gPoint, i.uv, 0), gAoStrength);

    if (gContrast != 0) {
        float3 curved = c * c * (3 - 2 * c);
        c = lerp(c, curved, gContrast);
    }
    if (gVibrance != 0) {
        float l = Luma(c);
        float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
        c = lerp(l.xxx, c, 1 + gVibrance * (1 - sat));
    }
    return float4(saturate(c), src.a);
}
