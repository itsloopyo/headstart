// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "textures12.h"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "unity_engine.h"

namespace uht::unity {
namespace {

// TextureFormat.RGBA32.
constexpr int kRgba32 = 4;
// HideFlags.HideAndDontSave.
constexpr int kHideAndDontSave = 61;

// UnityEngine.MipmapLimitDescriptor, all of it at its default. Unity follows `group`, so it must lie where Unity reads it
// (read off Jump Space's Texture2D constructor, Unity 6000.3.9).
struct MipmapLimit {
    bool use = false;
    void* group = nullptr;
};
static_assert(offsetof(MipmapLimit, group) == 8 && sizeof(MipmapLimit) == 16);

}  // namespace

Textures12::Textures12(Runtime& rt) : rt_(rt) {
    const std::string number = "System.Int32", texture = "UnityEngine.Texture";
    copy_ = StaticMember::Find(rt, rt.Find("UnityEngine.Graphics"), "CopyTexture",
                               {texture, number, number, number, number, number, number, texture, number, number, number, number},
                               "UnityEngine.Graphics::CopyTexture_Region");
    if (!copy_) missing_ = "UnityEngine.Graphics.CopyTexture";
    texture2D_ = rt.Require(kCoreModule, "UnityEngine", "Texture2D");
    FindWrap();
    hideFlagsSet_ = EngineMember::Find(rt, rt.Require(kCoreModule, "UnityEngine", "Object"), "set_hideFlags", {"UnityEngine.HideFlags"});
    if (!hideFlagsSet_ && missing_.empty()) missing_ = "UnityEngine.Object.set_hideFlags";
}

// Texture2D.CreateExternalTexture is this constructor and a check of its arguments, and is stripped from
// Blue Prince. The constructor every other one goes through is not, and takes more with each Unity.
void Textures12::FindWrap() {
    const std::vector<std::string> first{"System.Int32", "System.Int32", "UnityEngine.TextureFormat", "System.Int32", "System.Boolean", "System.IntPtr"};
    const std::vector<std::pair<Rest, std::vector<std::string>>> rests{
        {Rest::None, {}},
        {Rest::Bool, {"System.Boolean"}},
        {Rest::BoolBoolString, {"System.Boolean", "System.Boolean", "System.String"}},
        {Rest::BoolLimit, {"System.Boolean", "UnityEngine.MipmapLimitDescriptor"}},
    };
    for (const auto& [rest, more] : rests) {
        std::vector<std::string> params = first;
        params.insert(params.end(), more.begin(), more.end());
        const il::Method* m = rt_.MethodOf(texture2D_, ".ctor", params, false);
        if (!m || !m->pointer) continue;
        wrap_ = m;
        rest_ = rest;
        return;
    }
    if (missing_.empty()) missing_ = "UnityEngine.Texture2D constructor that takes a texture of ours";
}

il::Object* Textures12::Wrap(ID3D12Resource* ours, int width, int height) const {
    const auto native = reinterpret_cast<std::intptr_t>(ours);
    il::Object* made = rt_.Api().object_new(texture2D_);
    const GcHold hold(rt_.Api(), made);
    constexpr bool kLinear = false;
    switch (rest_) {
        case Rest::None: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native); break;
        case Rest::Bool: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false); break;
        case Rest::BoolBoolString:
            Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false, false, static_cast<il::Object*>(nullptr));
            break;
        case Rest::BoolLimit: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false, MipmapLimit{}); break;
    }
    hideFlagsSet_.On<void>(made, kHideAndDontSave);
    return made;
}

void Textures12::Copy(il::Object* from, int width, int height, il::Object* to, int x) const {
    copy_.Call<void>(from, 0, 0, 0, 0, width, height, to, 0, 0, x, 0);
}

}  // namespace uht::unity
