// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2027 itsloopyo

#include "engine_frame.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <wrl/client.h>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "stereo/stereo_presenter.h"
#include "eyes_math.h"
#include "view_hook.h"
#include "vr/headset.h"

namespace uht::exported {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;
using FrameFn = void(__fastcall*)(std::uint8_t* engine, unsigned flags);
using StateFn = std::uint8_t*(__fastcall*)(std::uint8_t* state);
using NextFn = std::uint8_t*(__fastcall*)(void* unused, std::uint8_t* view, bool active);
using CameraFn = std::uint8_t*(__fastcall*)(std::uint8_t* view);
using RebuildFn = void(__fastcall*)(std::uint8_t* camera, bool);

EngineFrame g_found;
FrameFn g_frame = nullptr;
std::unique_ptr<stereo::PresenterD3D11> g_presenter;

template <class T>
T& At(std::uint8_t* p, std::int64_t offset) {
    return *reinterpret_cast<T*>(p + offset);
}

std::uint8_t* SingleView(std::uint8_t* engine) {
    const RepeatedFrame& r = g_found.repeat;
    std::uint8_t* found = nullptr;
    auto** levels = At<std::uint8_t**>(engine, r.levels);
    const auto next = reinterpret_cast<NextFn>(r.nextActive);
    for (int i = 0, count = At<int>(engine, r.levelCount); i < count; ++i) {
        auto* current = At<std::uint8_t*>(levels[i], r.views);
        if (current && !At<char>(reinterpret_cast<StateFn>(r.stateOf)(current + r.viewState), r.active)) current = next(nullptr, current, true);
        if (!current) continue;
        if (found || next(nullptr, current, true)) return nullptr;
        found = current;
    }
    return found;
}

void Rebuild(std::uint8_t* camera) { reinterpret_cast<RebuildFn>(g_found.repeat.rebuildCamera)(camera, false); }

using Indexed = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
Indexed g_indexed = nullptr;
std::atomic<ID3D11DeviceContext*> g_context{};
// Monitor slots count up from 0, headset slots down from -2. -1 means no pair.
std::atomic<int> g_slot{-1};
headset::Headset g_headset;
std::mutex g_poseLock;
std::atomic<bool> g_begun{};
bool g_inside = false;

const vr::View* BeginHead(bool playing) {
    const std::lock_guard hold(g_poseLock);
    const bool up = g_headset.Begin(g_presenter->VrOn());
    g_begun.store(true);
    g_inside = up && playing && g_headset.Now() && g_context.load();
    return g_inside ? g_headset.Now() : nullptr;
}

// The device thread submits both world passes after the engine has built them.
// The screen is borrowed only for identification until the next Present.
ID3D11Texture2D* g_screen = nullptr;
ComPtr<ID3D11Texture2D> g_eyes;
UINT g_width, g_height;
DXGI_FORMAT g_format;
int g_copies;

ColourPass g_previous;

bool FullSize(ID3D11Resource* resource, DXGI_FORMAT format) {
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) return false;
    D3D11_TEXTURE2D_DESC d;
    texture->GetDesc(&d);
    return d.Format == format && d.Width == g_width && d.Height == g_height && d.MipLevels == 1 && d.ArraySize == 1 && d.SampleDesc.Count == 1;
}

void KeepThisEye(ID3D11DeviceContext* context, ID3D11Resource* output) {
    const auto previous = g_previous;
    g_previous = {};
    if (!FullSize(output, DXGI_FORMAT_R8G8B8A8_TYPELESS)) return;
    ID3D11ShaderResourceView* read[8]{};
    context->PSGetShaderResources(0, 8, read);
    ComPtr<ID3D11Resource> inputs[3];
    int n = 0;
    for (auto* v : read) {
        if (!v) continue;
        if (n < 3) v->GetResource(&inputs[n]);
        ++n;
        v->Release();
    }
    if (n != 3 || !FullSize(inputs[0].Get(), DXGI_FORMAT_R16G16_FLOAT) ||
        !FullSize(inputs[1].Get(), DXGI_FORMAT_R8G8B8A8_TYPELESS) || !FullSize(inputs[2].Get(), DXGI_FORMAT_R8G8B8A8_TYPELESS)) return;
    g_previous = {inputs[0].Get(), inputs[1].Get(), inputs[2].Get(), output};
    if (g_previous.BlendsHistoryAfter(previous)) {
        context->CopyResource(output, inputs[1].Get());
        static bool said = false;
        if (!said) {
            log::Line("3D: kept the current eye's colour before temporal anti-aliasing");
            said = true;
        }
    }
}

void STDMETHODCALLTYPE OnIndexed(ID3D11DeviceContext* context, UINT count, UINT start, INT base) {
    g_indexed(context, count, start, base);
    if (count != 3 || context != g_context.load(std::memory_order_relaxed) || !g_screen || g_copies >= 2 || g_slot.load() == -1) return;

    // Chrome ends each pass with one full-screen triangle on the swap chain.
    // The HUD follows the second triangle and uses non-indexed draws.
    ComPtr<ID3D11RenderTargetView> target;
    context->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return;
    ComPtr<ID3D11Resource> resource;
    target->GetResource(&resource);
    if (resource.Get() != g_screen) return KeepThisEye(context, resource.Get());
    g_previous = {};
    const D3D11_BOX box{0, 0, 0, g_width, g_height, 1};
    context->CopySubresourceRegion(g_eyes.Get(), 0, g_copies * g_width, 0, 0, resource.Get(), 0, &box);
    if (++g_copies == 2) {
        constexpr float transparent[4]{};
        context->ClearRenderTargetView(target.Get(), transparent);
    }
}

bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    const int slot = g_copies == 2 ? g_slot.exchange(-1) : -1;
    g_previous = {};
    g_copies = 0;
    g_screen = nullptr;
    // Sharing the first headset texture can temporarily switch DrawIndexed
    // on this context. Hook the entry used by the game before Present does that.
    if (!g_indexed && g_presenter->Wanted()) {
        try {
            cameraunlock::hooks::InstallHookOrThrow((*reinterpret_cast<void***>(context))[12], &OnIndexed, &g_indexed, "DrawIndexed");
        } catch (const std::exception& e) {
            g_presenter->Fail(e.what());
            return false;
        }
    }
    const bool begun = g_begun.exchange(false);
    bool drew = true;
    if (g_headset.Up() && g_headset.KeepsTime(begun)) {
        try {
            uht::view::PresentUnsynced(true);
            if (!g_headset.Shows()) g_presenter->LetGo();
            if (slot <= -2) g_headset.Show(device, screen, stereo::SplitD3D11::Pictures{g_eyes.Get(), screen}, -2 - slot);
            else if (slot == -1) g_headset.Show(device, screen, std::nullopt, 0);
        } catch (const std::exception& e) {
            g_headset.CannotBe(e.what());
        }
    } else {
        g_headset.Down();
        if (slot >= 0) g_presenter->TookAll(device, context, g_eyes.Get(), screen, slot);
        drew = g_presenter->Present(device, context, screen, mark);
    }
    if (!g_presenter->Wanted()) {
        g_context.store(nullptr);
        g_slot.store(-1);
        g_eyes.Reset();
        return drew;
    }
    D3D11_TEXTURE2D_DESC desc{};
    screen->GetDesc(&desc);
    if (desc.SampleDesc.Count != 1 || desc.Width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2) {
        g_presenter->Fail("The two views need a single-sample window up to 8192 pixels wide");
        return drew;
    }
    if (!g_eyes || context != g_context || desc.Width != g_width || desc.Height != g_height || desc.Format != g_format) {
        g_format = desc.Format;
        g_width = desc.Width;
        g_height = desc.Height;
        desc.Width *= 2;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        const HRESULT hr = device->CreateTexture2D(&desc, nullptr, g_eyes.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            g_presenter->Fail("Could not create the two-eye texture: " + std::to_string(hr));
            return drew;
        }
    }
    g_screen = screen;
    g_context.store(context);
    return drew;
}

bool Plan(std::uint8_t* camera, float scale, bool& inside, vr::Pose (&eyes)[2], float& distance) {
    const std::lock_guard hold(g_poseLock);
    inside = g_inside;
    if (inside) {
        const float vertical = std::abs(At<float>(camera, g_found.camera.projection + 5 * sizeof(float)));
        if (!std::isfinite(vertical) || vertical <= 0) return false;
        const float x = std::atan(1 / scale), y = std::atan(1 / vertical);
        const vr::Fov lens{-x, x, y, -y};
        for (int i = 0; i < 2; ++i) eyes[i] = g_headset.Now()->eyes[i].fromHead;
        g_slot.store(-2 - g_headset.Draw({lens, lens}));
    } else {
        if (g_headset.Up()) return false;
        // The pipe in the player's hand is about 26 cm from the camera. At a
        // 2 m screen distance its tip was 84 pixels apart in a 640-pixel eye.
        const auto plan = g_presenter->Begin(0.4);
        if (!plan) return false;
        distance = static_cast<float>(stereo::Separation(plan->depth, scale));
        g_slot.store(plan->slot);
    }
    return true;
}

void __fastcall OnFrame(std::uint8_t* engine, unsigned flags) {
    constexpr unsigned kUi = 4;
    if (!(flags & kUi) || !g_context.load() || !view::Playing()) return g_frame(engine, flags);
    auto* current = SingleView(engine);
    if (!current) return g_frame(engine, flags);
    auto* camera = reinterpret_cast<CameraFn>(g_found.repeat.cameraOf)(current);
    if (!camera) return g_frame(engine, flags);
    const auto& m = g_found.camera;
    const float scale = At<float>(camera, m.projection);
    if (!std::isfinite(scale) || scale <= 0) return g_frame(engine, flags);
    bool inside;
    vr::Pose eyes[2]{};
    float distance = 0;
    if (!Plan(camera, scale, inside, eyes, distance)) return g_frame(engine, flags);
    float viewMatrix[12], world[12];
    std::memcpy(viewMatrix, camera + m.view, sizeof viewMatrix);
    std::memcpy(world, camera + m.world, sizeof world);
    const auto place = [&](int i) {
        PlaceEye(world, eyes[i], &At<float>(camera, m.world), &At<float>(camera, m.view));
    };
    const auto restore = [&] {
        std::memcpy(camera + m.view, viewMatrix, sizeof viewMatrix);
        std::memcpy(camera + m.world, world, sizeof world);
        Rebuild(camera);
    };
    if (inside) {
        place(0);
        Rebuild(camera);
    }
    g_frame(engine, flags & ~kUi);
    try {
        TurnBack(g_found.repeat, engine);
    } catch (const std::exception& e) {
        restore();
        g_presenter->Fail(e.what());
        return;
    }
    if (inside) place(1);
    else MoveAside(m, camera, distance);
    Rebuild(camera);
    g_frame(engine, flags);
    restore();
}

}  // namespace

void StartEyes(const EngineFrame& frame, const std::wstring& settings) {
    g_found = frame;
    g_presenter = std::make_unique<stereo::PresenterD3D11>(settings, stereo::HudLayer{true, false}, &uht::view::PresentOurOwn);
    g_headset.HudWrites({true, false});
    view::UseHeadset(&BeginHead);
    uht::view::StartAimMarker(uht::view::Renderer::D3D11, "Direct3D 11");
    uht::view::ComposeD3D11Frames(&Present);
    cameraunlock::hooks::InstallHookOrThrow(frame.frame, &OnFrame, &g_frame, "the engine's frame");
    log::Line("3D: the Chrome Engine frame hook is installed");
}

}  // namespace uht::exported
