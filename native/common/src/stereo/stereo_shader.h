// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// The shader that packs two eyes, the HUD between them and the mouse pointer into the one picture
// a display takes, for Direct3D 9, 11 and 12 alike.
namespace uht::stereo {

// The constant buffer, laid out as HLSL packs it.
struct ShaderConstants {
    std::int32_t packing = 0;      // Packing, or kBehind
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
    std::int32_t hudOver = 0;         // the HUD was drawn over the picture in t4
    std::int32_t eyesMarked = 0;      // the eyes were kNoScene before the game drew into them
    std::int32_t hudWiped = 0;        // the picture in t4 may have been wiped before the HUD was drawn
    std::int32_t unused[2] = {};
};
static_assert(sizeof(ShaderConstants) == 128);

// What the eyes are cleared to where the engine draws every frame into the same ones: as good as black, in
// 8 bits and in 10, and told from it, so that a frame drawn without its scene is known by its picture.
inline constexpr float kNoScene[3] = {0, 1.0f / 255, 0};
inline constexpr float kEyesCleared[4] = {kNoScene[0], kNoScene[1], kNoScene[2], 0};

// The left eye alone, with no cover: what CompositorD3D11::DrawBehind and DrawWithHud pack.
inline constexpr std::int32_t kBehind = -1;

// Dubois, "A projection method to generate anaglyph stereo images", the red/cyan matrices he
// publishes for an LCD, applied in linear light.
inline constexpr char kShader[] = R"HLSL(
#ifdef SHADER_MODEL_3
float4 k[7] : register(c0);
static int packing = k[0].x, swapEyes = k[0].y, hud = k[0].z, hudAlphaSquared = k[0].w;
static int linearBlend = k[1].x, encode = k[1].y;
static float2 sceneShift = k[1].zw, hudShift = k[2].xy, aimShift = k[2].zw, aim = k[3].xy, aimReach = k[3].zw;
static float4 pointerBox = k[4];
static float2 mark = k[5].xy, size = k[5].zw;
static float markOpacity = k[6].x;
static int eyesUpsideDown = k[6].y, hudCoarse = k[6].z, redLast = k[6].w;
static const int hudOver = 0, eyesMarked = 0, hudWiped = 0;
sampler leftEye : register(s0);
sampler rightEye : register(s1);
sampler hudLayer : register(s2);
sampler pointerImage : register(s3);
sampler behindHud : register(s4);
#define TAP(picture, p) tex2Dlod(picture, float4(p, 0, 0))
struct V { float4 pos : POSITION; float2 uv : TEXCOORD0; };
V VSMain(V v) { return v; }
#else
cbuffer C : register(b0) {
    int packing; int swapEyes; int hud; int hudAlphaSquared;
    int linearBlend; int encode; float2 sceneShift;
    float2 hudShift; float2 aimShift;
    float2 aim; float2 aimReach;
    float4 pointerBox;
    float2 mark; float2 size;
    float markOpacity; int eyesUpsideDown; int hudCoarse; int hudOver;
    int eyesMarked; int hudWiped; int2 unused;
};
Texture2D leftEye : register(t0);
Texture2D rightEye : register(t1);
Texture2D hudLayer : register(t2);
Texture2D pointerImage : register(t3);
Texture2D behindHud : register(t4);
SamplerState smooth : register(s0);
#define TAP(picture, p) picture.SampleLevel(smooth, p, 0)

struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

V VSMain(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
#endif

// kNoScene
bool Unmarked(float3 c) { return any(abs(c - float3(0, 1.0 / 255, 0)) > 0.3 / 255); }

float3 ToLinear(float3 c) { c = saturate(c); return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 ToSrgb(float3 c) { c = saturate(c); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; }

bool Inside(float2 p) { return all(p >= 0) && all(p < 1); }

static bool sceneDrawn = true;
// Where the engine drew no scene, all of its picture is in the HUD's layer, and what that began as is gone or
// is all there is to show.
bool SceneDrawn() {
#ifndef SHADER_MODEL_3
    if (!eyesMarked) return true;
    float2 at;
    leftEye.GetDimensions(at.x, at.y);
    for (int i = 0; i < 9; ++i)
        if (Unmarked(leftEye.Load(int3(at * float2(1 + i % 3, 1 + i / 3) / 4, 0)).rgb)) return true;
    return false;
#else
    return true;
#endif
}

// The HUD's colour, already times its cover, and how much of the scene shows through it.
float4 Hud(float2 p) {
    if (!Inside(p)) return float4(0, 0, 0, 1);
    float4 h = TAP(hudLayer, p);
    float cover = saturate(h.a);
    if (hudAlphaSquared) cover = sqrt(cover);
    float3 behind = hudOver && sceneDrawn ? TAP(behindHud, p).rgb : float3(0, 0, 0);
    // Black with no cover is where nothing was drawn over what was wiped. Elsewhere it is black that was drawn
    // without its cover, as Unreal's canvas draws, and what was behind it comes out of the scene.
    if (hudWiped && h.a <= 0 && !any(h.rgb)) behind = float3(0, 0, 0);
    if (hudCoarse && !hudAlphaSquared && cover < 1) {
        // How far a colour was moved, out of how far black or white would have moved it, is the least that
        // can cover it, and tells the cover to a finer step than the 2 bits, within the sixth they may be
        // off by. Where the least is far less than they say, they are all there is.
        float3 moved = h.rgb - behind;
        float3 least3 = max(abs(moved) - (hudOver ? 2.0 / 1023 : 0), 0) / max(moved > 0 ? 1 - behind : behind, 0.02);
        float least = saturate(max(least3.r, max(least3.g, least3.b)));
        cover = lerp(cover, clamp(least, cover - 1.0 / 6, cover + 1.0 / 6), smoothstep(cover - 1.0 / 3, cover - 1.0 / 6, least));
    }
    return float4(h.rgb - behind * (1 - cover), 1 - cover);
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
    if (Inside(s)) c = eye == 0 ? TAP(leftEye, s).rgb : TAP(rightEye, s).rgb;
    if (eyesMarked && !Unmarked(c)) c = float3(0, 0, 0);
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
            float4 m = TAP(pointerImage, q);
            c = c * (1 - m.a) + m.rgb;
        }
    }
    return c;
}

#ifdef SHADER_MODEL_3
float4 PSMain(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR {
    float2 p = uv;
    int row = pixel.y;
#else
float4 PSMain(V v) : SV_Target {
    float2 p = v.uv;
    int row = v.pos.y;
#endif
    int eye = 0;
    float3 c;
    sceneDrawn = SceneDrawn();
    if (packing < 0) return float4(Eye(0, p), 0);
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
        else if (packing == 3) eye = row % 2;
        if (swapEyes && packing != 0) eye = 1 - eye;
        c = Eye(eye, p);
    }
#ifdef SHADER_MODEL_3
    if (redLast) c = c.bgr;
#endif
    return float4(encode ? ToLinear(c) : c, 1);
}
)HLSL";

}  // namespace uht::stereo
