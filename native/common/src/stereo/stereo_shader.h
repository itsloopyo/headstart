// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// The shader that packs two eyes, the HUD between them and the mouse pointer into the one picture
// a display takes, for Direct3D 11 and 12 alike.
namespace uht::stereo {

// The constant buffer, laid out as HLSL packs it.
struct ShaderConstants {
    std::int32_t packing = 0;      // Packing
    std::int32_t swapEyes = 0;
    std::int32_t hud = 0;          // a HUD layer was taken apart from the scene
    std::int32_t hudAlphaSquared = 0;
    std::int32_t linearBlend = 0;  // the game blends its HUD in linear light
    std::int32_t encode = 0;       // the target converts to sRGB itself, so it is handed linear light
    float sceneShift[2] = {};      // left, right: shares of the width
    float hudShift[2] = {};
    float aimShift[2] = {};
    float aim[2] = {};             // the crosshair where the game drew it, 0 to 1 from the top left
    float aimReach[2] = {};        // the HUD within the first is as deep as the aim, beyond the second as the HUD; shares of the height, 0 for none
    float pointer[4] = {};         // the mouse pointer's box, left, top, width, height, as deep as the HUD; width 0 for none
    float mark[2] = {};            // the free look marker where the left eye's scene has it
    float size[2] = {};            // one eye's picture in pixels
    float markOpacity = 0;         // 0 for none
    std::int32_t eyesUpsideDown = 0;  // the scenes' first row is their bottom one; the HUD's never is
    std::int32_t hudCoarse = 0;       // the HUD's cover came in 2 bits
    float pad = 0;
};
static_assert(sizeof(ShaderConstants) == 112);

// Dubois, "A projection method to generate anaglyph stereo images", the red/cyan matrices he
// publishes for an LCD, applied in linear light.
inline constexpr char kShader[] = R"HLSL(
cbuffer C : register(b0) {
    int packing; int swapEyes; int hud; int hudAlphaSquared;
    int linearBlend; int encode; float2 sceneShift;
    float2 hudShift; float2 aimShift;
    float2 aim; float2 aimReach;
    float4 pointerBox;
    float2 mark; float2 size;
    float markOpacity; int eyesUpsideDown; int hudCoarse; float pad;
};
Texture2D leftEye : register(t0);
Texture2D rightEye : register(t1);
Texture2D hudLayer : register(t2);
Texture2D pointerImage : register(t3);
SamplerState smooth : register(s0);

struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

V VSMain(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float3 ToLinear(float3 c) { c = saturate(c); return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 ToSrgb(float3 c) { c = saturate(c); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; }

bool Inside(float2 p) { return all(p >= 0) && all(p < 1); }

// The HUD's colour, already times its cover, and how much of the scene shows through it.
float4 Hud(float2 p) {
    if (!Inside(p)) return float4(0, 0, 0, 1);
    float4 h = hudLayer.SampleLevel(smooth, p, 0);
    float cover = saturate(h.a);
    if (hudAlphaSquared) cover = sqrt(cover);
    else if (hudCoarse && cover < 1) {
        // Nothing shines brighter than it covers, so what is bright tells its cover to a finer step than
        // the 2 bits, within the sixth they may be off by. What is dark has them alone.
        float light = max(h.r, max(h.g, h.b));
        cover = lerp(cover, clamp(light, cover - 1.0 / 6, cover + 1.0 / 6), smoothstep(cover - 1.0 / 3, cover - 1.0 / 6, light));
    }
    return float4(h.rgb, 1 - cover);
}

float3 Over(float3 scene, float4 top) {
    if (!linearBlend) return top.rgb + scene * top.a;
    return ToSrgb(ToLinear(top.rgb) + ToLinear(scene) * top.a);
}

// How far right this eye's HUD is moved at the HUD's own point h. Round the crosshair it is as deep
// as what the aim is on, so there is one crosshair and not two on it, and that wears off with the
// distance, so nothing drawn near it is torn.
float HudShift(int eye, float2 h) {
    if (aimReach.y <= 0) return hudShift[eye];
    float away = length((h - aim) * size) / size.y;
    return lerp(aimShift[eye], hudShift[eye], smoothstep(aimReach.x, aimReach.y, away));
}

// One eye's whole picture at p.
float3 Eye(int eye, float2 p) {
    float2 s = float2(p.x - sceneShift[eye], p.y);
    float3 c = float3(0, 0, 0);
    if (eyesUpsideDown) s.y = 1 - s.y;
    if (Inside(s)) c = eye == 0 ? leftEye.SampleLevel(smooth, s, 0).rgb : rightEye.SampleLevel(smooth, s, 0).rgb;
    if (hud) {
        // The HUD's point that lands here. The shift changes slowly enough across it to settle in a few steps.
        float2 h = p;
        for (int i = 0; i < 5; ++i) h.x = p.x - HudShift(eye, h);
        c = Over(c, Hud(h));
    }
    if (markOpacity > 0) {
        // The free look marker, the cross core's DrawAimMark draws: arms 9 pixels long and 2 thick
        // that start 3 from the middle, with a dark edge a pixel wide.
        float2 d = abs(float2(p.x - aimShift[eye], p.y) - mark) * size;
        float along = max(d.x, d.y), across = min(d.x, d.y);
        if (along >= 2 && along <= 13 && across <= 2) c = lerp(c, float3(0, 0, 0), 0.6 * markOpacity);
        if (along >= 3 && along <= 12 && across <= 1) c = lerp(c, float3(1, 1, 1), 0.9 * markOpacity);
    }
    if (pointerBox.z > 0) {
        float2 q = (float2(p.x - hudShift[eye], p.y) - pointerBox.xy) / pointerBox.zw;
        if (Inside(q)) {
            float4 m = pointerImage.SampleLevel(smooth, q, 0);
            c = c * (1 - m.a) + m.rgb;
        }
    }
    return c;
}

float4 PSMain(V v) : SV_Target {
    float2 p = v.uv;
    int eye = 0;
    float3 c;
    if (packing == 4) {
        float3 l = ToLinear(Eye(swapEyes ? 1 : 0, p));
        float3 r = ToLinear(Eye(swapEyes ? 0 : 1, p));
        c.r = dot(l, float3(0.437, 0.449, 0.164)) + dot(r, float3(-0.011, -0.032, -0.007));
        c.g = dot(l, float3(-0.062, -0.062, -0.024)) + dot(r, float3(0.377, 0.761, 0.009));
        c.b = dot(l, float3(-0.048, -0.050, -0.017)) + dot(r, float3(-0.026, -0.093, 1.234));
        c = ToSrgb(c);
    } else {
        if (packing == 1 || packing == 5) { eye = p.x >= 0.5; p.x = p.x * 2 - eye; }
        else if (packing == 2) { eye = p.y >= 0.5; p.y = p.y * 2 - eye; }
        else if (packing == 3) eye = (int)v.pos.y & 1;
        if (swapEyes && packing != 0) eye = 1 - eye;
        c = Eye(eye, p);
    }
    return float4(encode ? ToLinear(c) : c, 1);
}
)HLSL";

}  // namespace uht::stereo
