// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_size.h"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::saber::combine::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
using Microsoft::WRL::ComPtr;

constexpr int kWindowed = 0, kExclusive = 2;

Size* g = nullptr;
std::atomic<DWORD> g_remaking{0};  // the thread that has the game make its pictures anew

using ResizeTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, const DXGI_MODE_DESC*);
ResizeTargetFn g_resizeTarget = nullptr;
void* g_resizeTargetAt = nullptr;

// The game has its window follow the size it draws at.
HRESULT STDMETHODCALLTYPE ResizeTarget(IDXGISwapChain* swap, const DXGI_MODE_DESC* mode) {
    return g_remaking == GetCurrentThreadId() ? S_OK : g_resizeTarget(swap, mode);
}

void __fastcall ApplyDetour(void* game) { g->Apply(game); }

// Every swap chain of the process has the same methods, whichever device made it.
void* ResizeTargetOf() {
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    if (!window) throw std::runtime_error("no window for a swap chain to look at");
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc = {16, 16, {}, DXGI_FORMAT_R8G8B8A8_UNORM};
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11Device> device;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device,
                                                     nullptr, nullptr);
    constexpr int kResizeTarget = 14;
    void* const at = SUCCEEDED(hr) ? (*reinterpret_cast<void***>(swap.Get()))[kResizeTarget] : nullptr;
    swap.Reset(), device.Reset();
    DestroyWindow(window);
    if (!at) throw std::runtime_error("no swap chain to look at (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
    return at;
}

void Enable(void* at, const char* what) {
    if (const auto s = hooks::HookManager::Instance().EnableHook(at); s != hooks::HookStatus::Ok)
        throw std::runtime_error(std::string("the hook on ") + what + " did not go in: " + hooks::HookStatusToString(s));
}

}  // namespace

void Size::Make() {
    g = this;
    g_resizeTargetAt = ResizeTargetOf();
    hooks::CreateHookOrThrow(g_resizeTargetAt, reinterpret_cast<void*>(&ResizeTarget), &g_resizeTarget, "IDXGISwapChain::ResizeTarget");
    hooks::CreateHookOrThrow(reinterpret_cast<void*>(base_ + code_.apply), reinterpret_cast<void*>(&ApplyDetour), &applyOriginal,
                             "what takes new video settings up");
}

void Size::PutIn() {
    Enable(g_resizeTargetAt, "IDXGISwapChain::ResizeTarget");
    Enable(reinterpret_cast<void*>(base_ + code_.apply), "what takes new video settings up");
}

void Size::TakeOut() {
    for (void* const at : {reinterpret_cast<void*>(base_ + code_.apply), g_resizeTargetAt})
        if (const auto s = hooks::HookManager::Instance().DisableHook(at); s != hooks::HookStatus::Ok)
            log::Line("vr: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
}

void Size::Apply(void* game) {
    applyOriginal(game);
    const std::uint64_t want = want_;
    if (lost_.exchange(false) || want != have_) Remake(want);
}

void Size::Drawn(const Pixels& size) {
    // The game has a few frames under way while it makes its pictures anew.
    constexpr int kEnough = 30;
    const std::uint64_t have = have_;
    others_ = have && have == want_ && have != Pack(size) ? others_ + 1 : 0;
    // Once for each time that it changes: a size that the game never takes is not asked for over and over.
    if (others_ == kEnough) lost_ = true;
}

void Size::Remake(std::uint64_t size) {
    auto* const settings = *reinterpret_cast<std::uint8_t**>(base_ + code_.settings);
    int mode = 0;
    std::memcpy(&mode, settings + code_.mode, sizeof mode);
    if (size && mode == kExclusive) {
        have_ = 0;
        if (std::exchange(saidAlone_, true)) return;
        log::Line("vr: the game has the screen to itself and goes on at its size; a window or a borderless one gives a sharper picture in the headset");
        return;
    }
    have_ = size;
    saidAlone_ = false;
    Pixels window;
    std::memcpy(window.data(), settings + code_.width, sizeof window);
    if (size) {
        const Pixels ours{static_cast<std::uint32_t>(size >> 32), static_cast<std::uint32_t>(size)};
        std::memcpy(settings + code_.width, ours.data(), sizeof ours);
        std::memcpy(settings + code_.mode, &kWindowed, sizeof kWindowed);
    }
    g_remaking = GetCurrentThreadId();
    reinterpret_cast<void(__fastcall*)()>(base_ + code_.remake)();
    g_remaking = 0;
    std::memcpy(settings + code_.width, window.data(), sizeof window);
    std::memcpy(settings + code_.mode, &mode, sizeof mode);
    if (size) log::Line("vr: the game draws at %u x %u from here", static_cast<unsigned>(size >> 32), static_cast<unsigned>(size));
    else log::Line("vr: the game draws at its own size again");
}

}  // namespace uht::saber::combine::eyes
