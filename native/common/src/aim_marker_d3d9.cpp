// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_marker_d3d9.h"

#include <Windows.h>
#include <wrl/client.h>

#include <chrono>
#include <utility>

#include "monitor_pace.h"

#define CAMERAUNLOCK_DX9_OVERLAY_IMPLEMENTATION
#include <cameraunlock/rendering/dx9_overlay.h>

namespace uht::view::d3d9 {

namespace cr = ::cameraunlock::rendering;
namespace {

using DevicePresent = decltype(cr::detail9::DX9State::origPresent);
using ChainPresent = decltype(cr::detail9::DX9State::origSwapChainPresent);
DevicePresent g_present = nullptr;
ChainPresent g_chainPresent = nullptr;
const std::atomic<bool>* g_unsynced = nullptr;

// One Present may be made by way of the other.
bool& Deciding() {
    static thread_local bool deciding = false;
    return deciding;
}

// On the one thread that presents. The overlay's hooks pass on the Presents of a game's other windows as well, which `chain`
// tells from the game's own.
bool TooSoon(IDirect3DSwapChain9* chain) {
    static MonitorPace pace;
    static UINT hz = 0;
    static double askedAt = 0;
    constexpr double kAskEveryMs = 1000;
    D3DPRESENT_PARAMETERS is{};
    if (FAILED(chain->GetPresentParameters(&is))) return false;
    const double now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!hz || now - askedAt > kAskEveryMs) {
        D3DDISPLAYMODE mode{};
        hz = SUCCEEDED(chain->GetDisplayMode(&mode)) && mode.RefreshRate ? mode.RefreshRate : 60;
        askedAt = now;
    }
    return !pace.Shows(now, is.PresentationInterval, hz);
}

bool LeavesOutOf(IDirect3DDevice9* device, IDirect3DSwapChain9* presents) {
    if (!g_unsynced->load(std::memory_order_acquire) || Deciding()) return false;
    Microsoft::WRL::ComPtr<IDirect3DSwapChain9> own;
    if (FAILED(device->GetSwapChain(0, &own)) || (presents && presents != own.Get())) return false;
    // The game hears that its device is lost from Present.
    return device->TestCooperativeLevel() == D3D_OK && TooSoon(own.Get());
}

HRESULT __stdcall PresentOrNot(IDirect3DDevice9* device, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty) {
    if (LeavesOutOf(device, nullptr)) return D3D_OK;
    const bool outer = std::exchange(Deciding(), true);
    const HRESULT hr = g_present(device, from, to, window, dirty);
    Deciding() = outer;
    return hr;
}

HRESULT __stdcall ChainPresentOrNot(IDirect3DSwapChain9* chain, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty, DWORD flags) {
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device;
    if (SUCCEEDED(chain->GetDevice(&device)) && LeavesOutOf(device.Get(), chain)) return D3D_OK;
    const bool outer = std::exchange(Deciding(), true);
    const HRESULT hr = g_chainPresent(chain, from, to, window, dirty, flags);
    Deciding() = outer;
    return hr;
}

}  // namespace

bool Install(void (*draw)(cr::OverlayDrawList&), cr::OverlayLogFn log) {
    cr::SetDX9OverlayLogger(log);
    auto* overlay = new cr::DX9Overlay();
    overlay->SetRenderCallback(cr::DX9DrawListCallback(draw));
    if (!overlay->Install()) return false;
    if (overlay->PresentHooked()) return true;
    log("only the CreateDevice hook went in, which draws nothing for a device made before it");
    return false;
}

IDirect3DDevice9* DrawingDevice() { return static_cast<IDirect3DDevice9*>(cr::DX9DrawingDevice()); }

bool PutPaceIn(const std::atomic<bool>& on) {
    cr::detail9::DX9State& s = cr::detail9::State();
    if (!s.origPresent || !s.origSwapChainPresent) return false;
    g_unsynced = &on;
    g_present = s.origPresent;
    g_chainPresent = s.origSwapChainPresent;
    // Written while the game's thread may read them, which a pointer's own size allows.
    const auto put = [](auto& at, auto to) { InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&at), reinterpret_cast<void*>(to)); };
    put(s.origPresent, &PresentOrNot);
    put(s.origSwapChainPresent, &ChainPresentOrNot);
    return true;
}

void PaceOwn(const std::atomic<bool>& on) { g_unsynced = &on; }

bool LeavesOut(IDirect3DDevice9* device) { return g_unsynced && LeavesOutOf(device, nullptr); }

void ReadFrames(void (*read)(void* device)) { cr::SetDX9BeforePresentCallback(read); }

}  // namespace uht::view::d3d9
