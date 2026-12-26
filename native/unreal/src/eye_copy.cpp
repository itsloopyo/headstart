// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_copy.h"

#include <stdexcept>

namespace uht::eyes {

namespace {

namespace cu = ::cameraunlock::unreal;
constexpr std::uint8_t kOpaque = 0;  // EBlendMode's BLEND_Opaque

}  // namespace

EyeCopy::EyeCopy(const ue::Discovery& discovery, const cu::Reflection& refl, std::uintptr_t rendering)
    : rendering_(rendering), realSize_(discovery.layout.realSize) {
    const auto function = [&](const char* path) { return cu::ScriptFunction(refl, discovery.processEvent, path); };
    begin_ = function("/Script/Engine.KismetRenderingLibrary:BeginDrawCanvasToRenderTarget");
    for (const char* p : {"WorldContextObject", "TextureRenderTarget", "Canvas"}) begin_.Param(p, 8);
    // A shipping build leaves the context's name for a profiler out.
    context_ = static_cast<std::size_t>(begin_.Param("Context").size);
    draw_ = function("/Script/Engine.Canvas:K2_DrawTexture");
    draw_.Param("RenderTexture", 8);
    for (const char* p : {"ScreenPosition", "ScreenSize", "CoordinatePosition", "CoordinateSize", "PivotPoint"}) draw_.Param(p, 2 * realSize_);
    draw_.Param("RenderColor", 16);
    draw_.Param("BlendMode", 1);
    end_ = function("/Script/Engine.KismetRenderingLibrary:EndDrawCanvasToRenderTarget");
    end_.Param("WorldContextObject", 8);
    end_.Param("Context", context_);
    const auto gamma = refl.Find(discovery.objects.FindPath("/Script/Engine.TextureRenderTarget2D"), "TargetGamma");
    if (!gamma || gamma->size != 4) throw std::runtime_error("TextureRenderTarget2D has no TargetGamma that can be set");
    gammaAt_ = gamma->offset;
}

// At 0, which it comes with, a canvas may brighten what it draws for a screen.
void EyeCopy::Made(std::uintptr_t into) const { *reinterpret_cast<float*>(into + gammaAt_) = 1; }

void EyeCopy::Put(cu::ScriptFunction::Frame& frame, const char* name, const Vector2& v) const {
    if (realSize_ == 8) frame.Set(name, v);
    else
        frame.Set(name, std::array{static_cast<float>(v[0]), static_cast<float>(v[1])});
}

bool EyeCopy::Copy(std::uintptr_t world, std::uintptr_t right, std::uintptr_t into, int width, int height) const {
    cu::ScriptFunction::Frame begin(begin_);
    begin.Set("WorldContextObject", world);
    begin.Set("TextureRenderTarget", into);
    begin.Call(rendering_);
    const auto canvas = begin.Get<std::uintptr_t>("Canvas");
    if (canvas) {
        cu::ScriptFunction::Frame draw(draw_);
        draw.Set("RenderTexture", right);
        Put(draw, "ScreenPosition", {static_cast<double>(width), 0});
        Put(draw, "ScreenSize", {static_cast<double>(width), static_cast<double>(height)});
        Put(draw, "CoordinateSize", {1, 1});
        draw.Set("RenderColor", std::array<float, 4>{1, 1, 1, 1});
        draw.Set("BlendMode", kOpaque);
        draw.Call(canvas);
    }
    cu::ScriptFunction::Frame end(end_);
    end.Set("WorldContextObject", world);
    end.SetBytes("Context", begin.Bytes("Context"), context_);
    end.Call(rendering_);
    return canvas != 0;
}

}  // namespace uht::eyes
