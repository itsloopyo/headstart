// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The pass that puts what the game drew into a picture for a headset.
namespace uht::vr {

// PassConstants::kind.
enum class Pass : int {
    // An eye, texel for texel, and the aim mark over it.
    Eye,
    // The HUD that was drawn over nothing.
    Hud,
    // The whole screen.
    Screen,
    // An eye, as large as the target, which holds a HUD drawn over nothing. Blending puts it behind that.
    Behind,
};

struct PassConstants {
    int kind = 0;
    int upsideDown = 0;
    // How many of the source's texels make one of ours, each way.
    int shrink = 1;
    // The game's UI blends in linear light.
    int linearBlend = 0;
    // The left edge of what is drawn, and the source's size, in pixels.
    float origin = 0;
    float size[2]{};
    // The game's UI leaves its cover times itself in alpha.
    int alphaSquared = 0;
    // The middle of the aim mark from the left top edge of the eye's picture, and how far it reaches across and
    // down, in pixels. It reaches nowhere where there is none.
    float mark[4]{};
    // Where in the source an eye's picture starts, in pixels from its left edge.
    int from = 0;
    int to[2]{};  // target size, per eye on a flat screen
    int encode = 0;
    float pointer[4]{};
    float markOpacity = 0;
    // How far out a ring round the mark lies, in reaches of the mark. 0 for no ring.
    float markRing = 0;
    // A flat scope may lie over the HUD. Its black, known by being in every corner, is left off.
    int noBlack = 0;
    float padding = 0;
    // Drawn::inside.
    int inside[4]{};
    // The tangents to the left, right, upper and lower edge of the eye's picture.
    float lens[4]{};
    // Glass, with its radius in pixels behind the middle, which is 0 where there is none, and 1 behind up where it has a cross.
    float glassMiddle[4]{}, glassRight[4]{}, glassUp[4]{};
    // The game's reticle as Mark::Reticle has it, with 1 behind its middle, which is 0 where there is none.
    float reticleMiddle[4]{}, reticleRight[4]{}, reticleUp[4]{};
};
static_assert(sizeof(PassConstants) == 224);

inline constexpr char kPassShader[] = R"hlsl(
cbuffer Constants : register(b0) {
    int kind;
    int upsideDown;
    int shrink;
    int linearBlend;
    float origin;
    float2 size;
    int alphaSquared;
    float4 mark;
    int from;
    int2 to;
    int encode;
    float4 pointerBox;
    float markOpacity;
    float markRing;
    int noBlack;
    float padding;
    int4 inside;
    float4 lens;
    float4 glassMiddle;
    float4 glassRight;
    float4 glassUp;
    float4 reticleMiddle;
    float4 reticleRight;
    float4 reticleUp;
};
Texture2D<float4> source : register(t0);
Texture2D<float4> pointerImage : register(t1);
Texture2D<float4> hud : register(t2);
Texture2D<float4> magnified : register(t3);
Texture2D<float4> reticleImage : register(t4);
SamplerState smooth : register(s0);

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}

float3 Decode(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(abs(c + 0.055) / 1.055, 2.4); }
float3 Encode(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1 / 2.4) - 0.055; }

// Mirror's Edge's brightness setting lifts its bars from black, all of them alike: a corner of the screen says to what.
// With something of the HUD in that corner, what is all but black is a bar.
// A corner lighter than a quarter is taken for a screen that fades to white.
bool Bar(int2 at, float4 c) {
    if (inside.z <= 0 || (all(at >= inside.xy) && all(at < inside.zw)) || c.a < 1) return false;
    float4 corner = source.Load(int3(any(inside.xy > 0) ? int2(0, 0) : int2(size) - 1, 0));
    if (corner.a < 1 || any(corner.rgb > 64.5 / 255)) return all(c.rgb < 4.5 / 255);
    return all(abs(c.rgb - corner.rgb) < 2.5 / 255);
}

bool Black(float4 c) { return c.a >= 0.99 && all(c.rgb < 4.5 / 255); }

// Whether a flat scope lies over the game's picture, which is all of the HUD or what `inside` says.
bool UnderScope() {
    if (!noBlack) return false;
    int4 box = inside.z > 0 ? inside : int4(0, 0, int2(size));
    int2 a = box.xy + 1, b = box.zw - 2;
    return Black(source.Load(int3(a, 0))) && Black(source.Load(int3(b, 0))) && Black(source.Load(int3(a.x, b.y, 0))) && Black(source.Load(int3(b.x, a.y, 0)));
}

// A texel in linear light, its colour times its cover.
float4 Light(int2 at) {
    float4 c = source.Load(int3(min(at, int2(size) - 1), 0));
    if (kind == 2) return float4(Decode(saturate(c.rgb)), 1);
    if (Bar(at, c)) return 0;
    if (all(c.rgb < 4.5 / 255) && UnderScope()) return 0;
    float cover = saturate(c.a);
    if (alphaSquared) cover = sqrt(cover);
    if (linearBlend) return float4(Decode(saturate(c.rgb)), cover);
    float3 bare = saturate(c.rgb / max(cover, 1 / 255.0));
    float3 held = Decode(bare) * cover;
    // A glow has more colour than cover. The game adds it to what the screen shows, and the headset adds it in linear
    // light, where it all but goes in front of something bright. It is given the light that comes out as in the game
    // over a background of kBehind: over a brighter one it is fainter than the game's, over a darker one stronger. It
    // is never less than what is covered alone, or the edge of white text would go dark where rounding made a glow of it.
    // The faintest light keeps nearer its own: lifted as much, the unseen edges of a glow's picture show as a box.
    static const float kBehind = 0.2;
    float3 behind = kBehind * saturate((c.rgb - cover) * 10);
    float3 glow = Decode(saturate(c.rgb + behind * (1 - cover))) - Decode(behind) * (1 - cover);
    return float4(c.rgb > cover ? max(held, glow) : held, cover);
}

// Where an eye sees a flat thing in the world, from -1 to 1 to its right and up. `at` is in pixels from the left top corner
// of that eye's picture. False where it is behind the eye.
bool Meets(float2 at, float3 middle, float3 right, float3 up, out float2 on) {
    float3 ray = float3(lerp(lens.x, lens.y, at.x / size.x), lerp(lens.z, lens.w, at.y / size.y), -1);
    float3 faces = cross(right, up);
    float along = dot(middle, faces) / dot(ray, faces);
    float3 off = ray * along - middle;
    on = float2(dot(off, right) / dot(right, right), dot(off, up) / dot(up, up));
    return along > 0;
}

// The glass over an eye's picture.
float3 Glass(float3 c, float2 at) {
    float2 on;
    if (!Meets(at, glassMiddle.xyz, glassRight.xyz, glassUp.xyz, on)) return c;
    float reach = length(on), px = 1 / glassMiddle.w;
    if (reach > 1.03 + px) return c;
    float3 seen = saturate(magnified.SampleLevel(smooth, float2(on.x, upsideDown ? on.y : -on.y) * 0.5 + 0.5, 0).rgb);
    // Four thin bars with a gap round a dot: light with a dark edge, to stand out from whatever is behind them.
    float2 a = abs(on);
    float across = min(a.x, a.y), down = max(a.x, a.y);
    float bar = down > 0.05 && down < 0.3 ? across : 1;
    float mid = min(bar, max(reach - 1.5 * px, 0));
    float dark = 1 - smoothstep(1.5 * px, 2.5 * px, mid), light = 1 - smoothstep(0.25 * px, 1.25 * px, mid);
    if (glassUp.w > 0) seen = lerp(lerp(seen, 0, dark * 0.7), 1, light);
    seen = lerp(seen, 0.02, smoothstep(0.97 - px, 0.97 + px, reach));
    return lerp(seen, c, smoothstep(1.03 - px, 1.03 + px, reach));
}

float4 PSMain(float4 position : SV_Position) : SV_Target {
    float2 at = position.xy - float2(origin, 0);
    if (kind == 0) {
        int2 texel = int2(at);
        if (upsideDown) texel.y = int(size.y) - 1 - texel.y;
        float3 c = saturate(source.Load(int3(texel.x + from, texel.y, 0)).rgb);
        if (reticleMiddle.w > 0) {
            // Far away its picture is several times as fine as the eye's.
            float4 r = 0;
            for (int i = 0; i < 4; ++i) {
                float2 on;
                if (Meets(at + float2(i % 2, i / 2) * 0.5 - 0.25, reticleMiddle.xyz, reticleRight.xyz, reticleUp.xyz, on) && all(abs(on) < 1))
                    r += saturate(reticleImage.SampleLevel(smooth, float2(on.x, -on.y) * 0.5 + 0.5, 0));
            }
            r *= markOpacity / 4;
            c = saturate(r.rgb + c * (1 - r.a));
        }
        if (mark.z > 0) {
            // A light dot in a dark ring stands out from whatever is behind it.
            float2 away = (at - mark.xy) / mark.zw;
            float reach = length(away), soft = 1 / min(mark.z, mark.w);
            float dark = 1 - smoothstep(1 - soft, 1 + soft, reach), light = 1 - smoothstep(0.6 - soft, 0.6 + soft, reach);
            if (markRing > 0) {
                float off = abs(reach - markRing);
                dark = max(dark, 1 - smoothstep(0.75 - soft, 0.75 + soft, off));
                light = max(light, 1 - smoothstep(0.4 - soft, 0.4 + soft, off));
            }
            c = lerp(c, lerp(lerp(c, 0, dark * 0.7), 1, light), markOpacity);
        }
        if (glassMiddle.w > 0) c = Glass(c, at);
        return float4(c, 1);
    }
    if (kind == 3) {
        uint2 whole;
        source.GetDimensions(whole.x, whole.y);
        float3 c = 0;
        for (int i = 0; i < 4; ++i) {
            float2 p = (position.xy + float2(i % 2, i / 2) * 0.5 - 0.25) / to * size;
            if (upsideDown) p.y = size.y - p.y;
            c += source.SampleLevel(smooth, clamp(p, 0.5, size - 0.5) / whole, 0).rgb;
        }
        c = saturate(c / 4);
        if (linearBlend || alphaSquared) {
            float4 h = hud.Load(int3(int2(position.xy), 0));
            float cover = saturate(h.a);
            if (alphaSquared) cover = sqrt(cover);
            if (linearBlend) c = Encode(Decode(saturate(h.rgb)) + Decode(c) * (1 - cover));
            else c = h.rgb + c * (1 - cover);
        }
        return float4(encode ? Decode(c) : c, 1);
    }
    float4 sum = 0;
    for (int y = 0; y < shrink; ++y)
        for (int x = 0; x < shrink; ++x) sum += Light(int2(at) * shrink + int2(x, y));
    sum /= shrink * shrink;
    float4 result = float4(Encode(saturate(sum.rgb)), sum.a);
    if (pointerBox.z > 0) {
        float2 uv = (at / to - pointerBox.xy) / pointerBox.zw;
        if (all(uv >= 0) && all(uv < 1)) {
            float4 cursor = pointerImage.SampleLevel(smooth, uv, 0);
            result = cursor + result * (1 - cursor.a);
        }
    }
    return result;
}
)hlsl";

}  // namespace uht::vr
