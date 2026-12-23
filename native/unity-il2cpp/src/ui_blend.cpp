// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ui_blend.h"

#include <Windows.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "stereo_engine.h"
#include "stereo_layers.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// TextureFormat.RGBA32, whose fourth byte is alpha, and GL.QUADS.
constexpr int kRgba32 = 4;
constexpr int kQuads = 7;
constexpr int kSide = 4;

struct Color {
    float r, g, b, a;
};

// Everything the drawing calls, or the first of it the build has not.
class Drawing {
public:
    explicit Drawing(Runtime& rt) : rt_(rt) {
        il::Class* gl = Find("UnityEngine.GL");
        renderTexture_ = Find("UnityEngine.RenderTexture");
        texture_ = Find("UnityEngine.Texture2D");
        Find(material_, Find("UnityEngine.Canvas"), "GetDefaultCanvasMaterial", {}, true);
        Find(setPass_, Find("UnityEngine.Material"), "SetPass", {"System.Int32"}, false);
        Find(newTarget_, renderTexture_, ".ctor", {"System.Int32", "System.Int32", "System.Int32"}, false);
        Find(bound_, renderTexture_, "get_active", {}, true);
        Find(bind_, renderTexture_, "set_active", {"UnityEngine.RenderTexture"}, true);
        Find(newTexture_, texture_, ".ctor", {"System.Int32", "System.Int32", "UnityEngine.TextureFormat", "System.Boolean"}, false);
        Find(readPixels_, texture_, "ReadPixels", {"UnityEngine.Rect", "System.Int32", "System.Int32"}, false);
        Find(clear_, gl, "Clear", {"System.Boolean", "System.Boolean", "UnityEngine.Color"}, true);
        Find(push_, gl, "PushMatrix", {}, true);
        Find(ortho_, gl, "LoadOrtho", {}, true);
        Find(begin_, gl, "Begin", {"System.Int32"}, true);
        Find(color_, gl, "Color", {"UnityEngine.Color"}, true);
        Find(vertex_, gl, "Vertex3", {"System.Single", "System.Single", "System.Single"}, true);
        Find(end_, gl, "End", {}, true);
        Find(pop_, gl, "PopMatrix", {}, true);
        Find(destroy_, Find("UnityEngine.Object"), "Destroy", {"UnityEngine.Object"}, true);
        FindBytes();
        if (il::Class* shader = rt.Find("UnityEngine.Shader")) {
            shader_ = rt.MethodOf(rt.Require(kCoreModule, "UnityEngine", "Material"), "get_shader", std::vector<std::string>{}, false);
            supported_ = EngineMember::Find(rt, shader, "get_isSupported");
        }
    }

    const std::string& Missing() const { return missing_; }

    // The game's HUD is drawn with a kit of its own then (The Forest's NGUI), and those blend as the older
    // Unity does. What stands in for a shader that is not in the build is not supported either.
    bool NoUiShader() const {
        if (!material_ || !material_->pointer || !shader_ || !shader_->pointer || !supported_) return false;
        return !supported_.On<bool>(Call<il::Object*>(shader_, Call<il::Object*>(material_)));
    }

    // What the material at half cover leaves in the alpha of a cleared picture, 0 to 1.
    float HalfCoverLeft() const {
        const il::Api& api = rt_.Api();
        il::Object* target = api.object_new(renderTexture_);
        const GcHold holdTarget(api, target);
        Call<void>(newTarget_, target, kSide, kSide, 0);
        il::Object* read = api.object_new(texture_);
        const GcHold holdRead(api, read);
        Call<void>(newTexture_, read, kSide, kSide, kRgba32, false);
        il::Object* material = Call<il::Object*>(material_);
        il::Object* before = Call<il::Object*>(bound_);
        float alpha = 0;
        bool pushed = false;
        DrawAndPutBack(
            [&] {
                Call<void>(bind_, target);
                Call<void>(clear_, true, true, Color{0, 0, 0, 0});
                Call<void>(push_);
                pushed = true;
                Call<void>(ortho_);
                Call<bool>(setPass_, material, 0);
                Call<void>(begin_, kQuads);
                Call<void>(color_, Color{1, 1, 1, 0.5f});
                for (const auto& [x, y] : {std::pair{0.f, 0.f}, std::pair{0.f, 1.f}, std::pair{1.f, 1.f}, std::pair{1.f, 0.f}}) Call<void>(vertex_, x, y, 0.f);
                Call<void>(end_);
                Call<void>(readPixels_, read, Rect{0, 0, kSide, kSide}, 0, 0);
                const auto* bytes = static_cast<const std::uint8_t*>(il::Elements(Call<il::Array*>(bytes_, read)));
                alpha = static_cast<float>(bytes[(kSide + 1) * 4 + 3]) / 255;
            },
            [&] {
                if (pushed) Call<void>(pop_);
                Call<void>(bind_, before);
                Call<void>(destroy_, target);
                Call<void>(destroy_, read);
            });
        return alpha;
    }

private:
    il::Class* Find(const char* type) {
        il::Class* c = rt_.Find(type);
        if (!c && missing_.empty()) missing_ = type;
        return c;
    }

    void Find(const il::Method*& slot, il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic) {
        slot = c ? rt_.MethodOf(c, name, params, isStatic) : nullptr;
        if (c && (!slot || !slot->pointer) && missing_.empty()) missing_ = rt_.FullName(c) + "." + name;
    }

    // Texture2D.GetRawTextureData() that answers a byte[], not the generic one that answers a NativeArray.
    void FindBytes() {
        const il::Api& api = rt_.Api();
        void* iter = nullptr;
        while (const il::Method* m = texture_ ? api.class_get_methods(texture_, &iter) : nullptr) {
            if (std::string_view(api.method_get_name(m)) != "GetRawTextureData" || api.method_get_param_count(m) != 0 || !m->pointer) continue;
            if (api.type_get_type(api.method_get_return_type(m)) != il::kSzArray) continue;
            bytes_ = m;
            return;
        }
        if (missing_.empty()) missing_ = "UnityEngine.Texture2D.GetRawTextureData";
    }

    Runtime& rt_;
    std::string missing_;
    const il::Method* shader_ = nullptr;
    EngineMember supported_;
    il::Class* renderTexture_ = nullptr;
    il::Class* texture_ = nullptr;
    const il::Method *material_ = nullptr, *setPass_ = nullptr, *newTarget_ = nullptr, *bound_ = nullptr, *bind_ = nullptr, *newTexture_ = nullptr,
                     *readPixels_ = nullptr, *bytes_ = nullptr, *clear_ = nullptr, *push_ = nullptr, *ortho_ = nullptr, *begin_ = nullptr,
                     *color_ = nullptr, *vertex_ = nullptr, *end_ = nullptr, *pop_ = nullptr, *destroy_ = nullptr;
};

// UnityPlayer.dll's own version, whose first part is Unity's: 2022, or 6000 for Unity 6.
int UnityMajor() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(GetModuleHandleW(L"UnityPlayer.dll"), path, MAX_PATH);
    if (length == 0 || length == MAX_PATH) throw std::runtime_error("UnityPlayer.dll has no path to read its version by");
    std::vector<std::uint8_t> info(GetFileVersionInfoSizeW(path, nullptr));
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT size = 0;
    if (info.empty() || !GetFileVersionInfoW(path, 0, static_cast<DWORD>(info.size()), info.data()) ||
        !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&fixed), &size))
        throw std::runtime_error("UnityPlayer.dll's version cannot be read (" + std::to_string(GetLastError()) + ")");
    return HIWORD(fixed->dwFileVersionMS);
}

// Measured: Unity 2019.4 leaves the square; 2021.3, 2022.2 and 6000.3 the cover itself. 2020 is taken to be as 2019.4.
constexpr int kFirstWithCover = 2021;

}  // namespace

bool UiAlphaSquared(Runtime& rt) {
    const Drawing drawing(rt);
    if (drawing.NoUiShader()) {
        log::Line("3d: the game is built without Unity's UI shader, so its HUD is taken to leave its cover's square in alpha");
        return true;
    }
    if (!drawing.Missing().empty()) {
        const int major = UnityMajor();
        const bool squared = major < kFirstWithCover;
        log::Line("3d: this game's build has no %s to see with, so its UI is taken to leave %s in alpha, by its Unity %d alone", drawing.Missing().c_str(),
                  squared ? "its cover's square" : "its cover itself", major);
        return squared;
    }
    const float left = drawing.HalfCoverLeft();
    const bool squared = CoverSquared(left);
    log::Line("3d: the UI drawn at half cover leaves %.2f in alpha, %s", left, squared ? "its square" : "the cover itself");
    return squared;
}

}  // namespace uht::unity
