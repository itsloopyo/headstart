// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_reset.h"

#include <array>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::d3d9_reset {
namespace {

using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

constexpr std::size_t kKinds = 4;

// g_targets is touched only under g_adding; each original is set before its hook is enabled.
std::array<void*, kKinds> g_targets{};
std::array<ResetFn, kKinds> g_originals{};
std::mutex g_adding;
std::array<std::atomic<Before>, 4> g_listeners{};
std::atomic<After> g_after{nullptr};
// What the last Reset returned when it failed: a game may ask again every frame until one works.
std::atomic<HRESULT> g_failed{D3D_OK};

// One detour per hooked Reset, so each knows its own original without asking
// the device's vtable, which another mod may have pointed elsewhere.
// noexcept: nothing may unwind through the game's call into Direct3D.
template <std::size_t I>
HRESULT STDMETHODCALLTYPE Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) noexcept {
    for (const std::atomic<Before>& listener : g_listeners)
        if (const Before before = listener.load(std::memory_order_acquire)) before(device, params);
    HRESULT result = g_originals[I](device, params);
    if (const After after = g_after.load(std::memory_order_acquire); after && after(device, params, result)) {
        result = g_originals[I](device, params);
        if (FAILED(result))
            cameraunlock::logging::Line("d3d9: FAILED: the device could not be reset the game's own way either (0x%08lX), so the game may show nothing from here",
                                        static_cast<unsigned long>(result));
    }
    const HRESULT before = g_failed.exchange(FAILED(result) ? result : D3D_OK);
    if (FAILED(result) && result != before)
        cameraunlock::logging::Line("d3d9: Reset returned 0x%08lX", static_cast<unsigned long>(result));
    else if (SUCCEEDED(result) && FAILED(before))
        cameraunlock::logging::Line("d3d9: Reset works again");
    return result;
}

template <std::size_t... I>
constexpr std::array<void*, kKinds> Detours(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&Reset<I>)...};
}
const std::array<void*, kKinds> kDetours = Detours(std::make_index_sequence<kKinds>{});

void HookResetOf(IDirect3DDevice9* device) {
    void* const target = (*reinterpret_cast<void***>(device))[kResetSlot];
    std::size_t i = 0;
    for (; i < kKinds && g_targets[i]; ++i)
        if (g_targets[i] == target) return;
    if (i == kKinds) throw std::logic_error("more than four kinds of Direct3D 9 device to hook Reset on");
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(target, kDetours[i], &g_originals[i], "IDirect3DDevice9::Reset");
    cameraunlock::hooks::EnableHookOrThrow(target, "IDirect3DDevice9::Reset");
    g_targets[i] = target;
}

}  // namespace

void Listen(IDirect3DDevice9* device, Before before) {
    std::lock_guard<std::mutex> held(g_adding);
    HookResetOf(device);
    for (const std::atomic<Before>& listener : g_listeners)
        if (listener.load(std::memory_order_relaxed) == before) return;
    for (std::atomic<Before>& listener : g_listeners) {
        if (listener.load(std::memory_order_relaxed)) continue;
        listener.store(before, std::memory_order_release);
        return;
    }
    throw std::logic_error("more than four listeners on IDirect3DDevice9::Reset");
}

void ListenAfter(After after) {
    After none = nullptr;
    if (!g_after.compare_exchange_strong(none, after) && none != after) throw std::logic_error("two parts of a backend that hear what a Reset came to");
}

}  // namespace uht::d3d9_reset
