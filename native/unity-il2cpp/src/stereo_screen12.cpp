// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_screen12.h"

#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "aim_marker_overlay.h"
#include "spent.h"

namespace uht::unity {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kSlots = stereo::PresenterD3D11::kSlots;
// Which of a pair of textures.
constexpr int kEyes = 0, kHud = 1;
// TextureFormat.RGBA32.
constexpr int kRgba32 = 4;

struct Color {
    float r, g, b, a;
};

// UnityEngine.MipmapLimitDescriptor, all of it at its default.
struct MipmapLimit {
    void* group = nullptr;
    bool ignore = false;
};

// Leaked, as the overlays are: taking them down at exit would run under the loader lock.
stereo::PresenterD3D12* g_presenter = nullptr;

struct Pair {
    ComPtr<ID3D12Resource> textures[2];
};

// Leaked, for the same reason.
struct Textures {
    std::mutex lock;  // guards the two below
    // By their number: a frame drawn into the last pair is on its way still when the next is made.
    std::map<int, Pair> pairs;
    Spent<Pair> spent;
    // The presenting thread only.
    ComPtr<ID3D12Fence> fence;
    UINT64 signalled = 0;
};
Textures& g_textures = *new Textures;

// What the render thread is told of a pair: that a frame is drawn into it, by the frame's slot, or one of these.
constexpr int kFlat = kSlots, kDone = kSlots + 1;
constexpr int kEvents = kSlots + 2;

void __stdcall Drew(int id) {
    const int number = id / kEvents, what = id % kEvents;
    if (what == kFlat) {
        g_presenter->Drew({});
        return;
    }
    Pair pair;
    {
        const std::lock_guard<std::mutex> hold(g_textures.lock);
        if (what == kDone) {
            auto done = g_textures.pairs.extract(number);
            if (done) g_textures.spent.Add(std::move(done.mapped()), kSlots);
            return;
        }
        pair = g_textures.pairs[number];
    }
    stereo::Pictures12 frame;
    frame.eyes = pair.textures[kEyes].Get();
    frame.hud = pair.textures[kHud].Get();
    frame.slot = what;
    g_presenter->Drew(frame);
}

void LetGoOfSpent(ID3D12Device* device, ID3D12CommandQueue* queue) {
    Textures& t = g_textures;
    const std::lock_guard<std::mutex> hold(t.lock);
    if (t.spent.Empty()) return;
    const auto signal = [&]() -> UINT64 {
        if (!t.fence && FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&t.fence)))) return 0;
        return SUCCEEDED(queue->Signal(t.fence.Get(), t.signalled + 1)) ? ++t.signalled : 0;
    };
    t.spent.Presented(signal, [&t] { return t.fence ? t.fence->GetCompletedValue() : 0; });
}

bool Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    const bool drew = g_presenter->Present(device, queue, screen, mark);
    LetGoOfSpent(device, queue);
    return drew;
}

ID3D12Resource* Make(int pair, int which, ID3D12Resource* like) {
    ComPtr<ID3D12Device> device;
    if (FAILED(like->GetDevice(IID_PPV_ARGS(&device)))) throw std::runtime_error("a texture of the game's has no Direct3D 12 device");
    const D3D12_RESOURCE_DESC desc = like->GetDesc();
    ComPtr<ID3D12Resource> made = stereo::MakeEyes(device.Get(), static_cast<UINT>(desc.Width) * (which == kEyes ? 2 : 1), desc.Height, desc.Format);
    const std::lock_guard<std::mutex> hold(g_textures.lock);
    g_textures.pairs[pair].textures[which] = made;
    return made.Get();
}

}  // namespace

void StartPresenter12(stereo::PresenterD3D11& presenter) {
    if (!g_presenter) g_presenter = new stereo::PresenterD3D12(presenter);
}

void ShowPresenter12() { view::ComposeD3D12Frames(&Present); }

StereoScreen12::StereoScreen12(Runtime& rt, const StereoEngine& engine) : rt_(rt), engine_(engine) {
    const auto managed = [&](il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic) {
        const il::Method* m = rt.MethodOf(c, name, params, isStatic);
        if (!m || !m->pointer) Lacks(rt.FullName(c) + "." + name);
        return m;
    };
    // A module of its own since Unity 2017.2, which a game that takes no screenshots is built without.
    capture_ = StaticMember::Find(rt, rt.Find("UnityEngine.ScreenCapture"), "CaptureScreenshotIntoRenderTexture", {"UnityEngine.RenderTexture"},
                                  "UnityEngine.ScreenCapture::CaptureScreenshotIntoRenderTexture");
    if (!capture_) Lacks("UnityEngine.ScreenCapture.CaptureScreenshotIntoRenderTexture");
    const std::string number = "System.Int32", texture = "UnityEngine.Texture";
    copy_ = StaticMember::Find(rt, rt.Find("UnityEngine.Graphics"), "CopyTexture",
                               {texture, number, number, number, number, number, number, texture, number, number, number, number},
                               "UnityEngine.Graphics::CopyTexture_Region");
    if (!copy_) Lacks("UnityEngine.Graphics.CopyTexture");
    renderTexture_ = rt.Require(kCoreModule, "UnityEngine", "RenderTexture");
    texture2D_ = rt.Require(kCoreModule, "UnityEngine", "Texture2D");
    newTarget_ = managed(renderTexture_, ".ctor", {number, number, number}, false);
    create_ = managed(renderTexture_, "Create", {}, false);
    native_ = EngineMember::Find(rt, rt.Require(kCoreModule, "UnityEngine", "Texture"), "GetNativeTexturePtr");
    if (!native_) Lacks("UnityEngine.Texture.GetNativeTexturePtr");
    il::Class* gl = rt.Require(kCoreModule, "UnityEngine", "GL");
    clear_ = managed(gl, "Clear", {"System.Boolean", "System.Boolean", "UnityEngine.Color"}, true);
    viewport_ = managed(gl, "Viewport", {"UnityEngine.Rect"}, true);
    destroy_ = managed(rt.Require(kCoreModule, "UnityEngine", "Object"), "Destroy", {"UnityEngine.Object"}, true);
    FindWrap(texture2D_);
}

void StereoScreen12::Lacks(const std::string& member) {
    if (missing_.empty()) missing_ = member;
}

// Texture2D.CreateExternalTexture is this constructor and a check of its arguments, and is stripped from
// Blue Prince. The constructor every other one goes through is not, and takes more with each Unity.
void StereoScreen12::FindWrap(il::Class* texture) {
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
        const il::Method* m = rt_.MethodOf(texture, ".ctor", params, false);
        if (!m || !m->pointer) continue;
        wrap_ = m;
        rest_ = rest;
        return;
    }
    Lacks("UnityEngine.Texture2D constructor that takes a texture of ours");
}

void StereoScreen12::Take(Step step, int slot) {
    if (step == Step::Left) Match(engine_.ScreenWidth(), engine_.ScreenHeight());
    capture_.Call<void>(screen_.object);
    copy_.Call<void>(screen_.object, 0, 0, 0, 0, width_, height_, step == Step::Hud ? hud_.object : eyes_.object, 0, 0, step == Step::Right ? width_ : 0, 0);
    if (step == Step::Right) {
        engine_.OnRenderThread(&Drew, pair_ * kEvents + slot);
        return;
    }
    // It clears no more than the viewport, and the split camera's is a corner.
    Call<void>(viewport_, Rect{0, 0, static_cast<float>(width_), static_cast<float>(height_)});
    Call<void>(clear_, true, true, step == Step::Left ? Color{0, 0, 0, 0} : Color{0, 0, 0, 1});
}

void StereoScreen12::Flat() const { engine_.OnRenderThread(&Drew, kFlat); }

void StereoScreen12::LetGo() {
    if (!screen_.object) return;
    Drop(screen_);
    Drop(eyes_);
    Drop(hud_);
    width_ = height_ = 0;
    engine_.OnRenderThread(&Drew, pair_++ * kEvents + kDone);
}

void StereoScreen12::Match(int width, int height) {
    if (width == width_ && height == height_) return;
    LetGo();
    il::Object* target = rt_.Api().object_new(renderTexture_);
    screen_ = Keep(target);
    Call<void>(newTarget_, target, width, height, 0);
    engine_.Hide(target);
    // It has no Direct3D texture until it is created.
    Call<bool>(create_, target);
    void* native = native_.On<void*>(target);
    const std::string size = std::to_string(width) + " x " + std::to_string(height);
    if (!native) throw std::runtime_error("Unity made no texture of " + size);
    eyes_ = Ours(kEyes, native, width * 2, height);
    hud_ = Ours(kHud, native, width, height);
    width_ = width;
    height_ = height;
}

StereoScreen12::Texture StereoScreen12::Keep(il::Object* made) const { return {made, GcHold(rt_.Api(), made)}; }

void StereoScreen12::Drop(Texture& t) const {
    if (t.object && !rt_.Destroyed(t.object)) Call<void>(destroy_, t.object);
    t = {};
}

StereoScreen12::Texture StereoScreen12::Ours(int which, void* like, int width, int height) const {
    const auto native = reinterpret_cast<std::intptr_t>(Make(pair_, which, static_cast<ID3D12Resource*>(like)));
    il::Object* made = rt_.Api().object_new(texture2D_);
    Texture t = Keep(made);
    constexpr bool kLinear = false;
    switch (rest_) {
        case Rest::None: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native); break;
        case Rest::Bool: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false); break;
        case Rest::BoolBoolString:
            Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false, false, static_cast<il::Object*>(nullptr));
            break;
        case Rest::BoolLimit: Call<void>(wrap_, made, width, height, kRgba32, 1, kLinear, native, false, MipmapLimit{}); break;
    }
    engine_.Hide(made);
    return t;
}

}  // namespace uht::unity
