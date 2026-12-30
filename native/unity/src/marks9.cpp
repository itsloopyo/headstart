// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "marks9.h"

#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <mutex>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::unity::marks9 {
namespace {

using Microsoft::WRL::ComPtr;
using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);

// IDirect3DDevice9::Clear's place in the device's method table.
constexpr std::size_t kClearSlot = 43;
// More than the drawing thread is ever behind the one that marks: a frame has three at most.
constexpr int kMarks = 64;
// Depth is 0 to 1. Whole numbers of this size are exact in a float.
constexpr float kFirst = -4096.0f;

struct Event {
    EventFn call = nullptr;
    int id = 0;
};

std::mutex g_lock;  // guards the two below
std::array<Event, kMarks> g_events{};
int g_next = 0;

void* g_target = nullptr;
ClearFn g_original = nullptr;

Event Marked(DWORD flags, float depth) {
    if ((flags & D3DCLEAR_TARGET) || !(flags & D3DCLEAR_ZBUFFER) || !(depth <= kFirst && depth > kFirst - kMarks)) return {};
    const std::lock_guard<std::mutex> hold(g_lock);
    return g_events[static_cast<std::size_t>(kFirst - depth)];
}

// noexcept: nothing may unwind through the game's call into Direct3D.
HRESULT STDMETHODCALLTYPE Clear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float depth, DWORD stencil) noexcept {
    const Event marked = Marked(flags, depth);
    if (!marked.call) return g_original(device, count, rects, flags, colour, depth, stencil);
    marked.call(marked.id);
    return D3D_OK;
}

}  // namespace

void Watch(IUnknown* texture) {
    ComPtr<IDirect3DTexture9> ours;
    ComPtr<IDirect3DDevice9> device;
    if (!texture || FAILED(texture->QueryInterface(IID_PPV_ARGS(&ours))) || FAILED(ours->GetDevice(&device)))
        throw std::runtime_error("the game's textures are not Direct3D 9's");
    void* const target = (*reinterpret_cast<void***>(device.Get()))[kClearSlot];
    if (target == g_target) return;
    if (g_target) throw std::runtime_error("the game has two kinds of Direct3D 9 device");
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(target, reinterpret_cast<void*>(&Clear), &g_original, "IDirect3DDevice9::Clear");
    cameraunlock::hooks::EnableHookOrThrow(target, "IDirect3DDevice9::Clear");
    g_target = target;
}

float Mark(EventFn event, int id) {
    const std::lock_guard<std::mutex> hold(g_lock);
    const int at = g_next;
    g_next = (g_next + 1) % kMarks;
    g_events[static_cast<std::size_t>(at)] = {event, id};
    return kFirst - static_cast<float>(at);
}

}  // namespace uht::unity::marks9
