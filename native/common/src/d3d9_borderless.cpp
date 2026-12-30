// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_borderless.h"

#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <utility>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "borderless_window.h"
#include "d3d9_gamma.h"
#include "d3d9_reset.h"

namespace uht::d3d9_borderless {
namespace {

namespace log = ::cameraunlock::logging;

constexpr std::size_t kTestCooperativeLevelSlot = 3;
constexpr std::size_t kSetGammaRampSlot = 21;
constexpr wchar_t kClass[] = L"HeadStartPicture";

enum class State {
    Off,
    Asking,     // the device says it is lost, then that it has to be reset
    Switching,  // being reset with a window's parameters
    Window,
};

using TestFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using SetGammaRampFn = void(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, const D3DGAMMARAMP*);
TestFn g_test = nullptr;
SetGammaRampFn g_setGammaRamp = nullptr;
void* g_testAt = nullptr;

// The game may test its device from a thread that loads.
std::atomic<State> g_state{State::Off};
std::atomic<IDirect3DDevice9*> g_device{nullptr};
std::atomic<ULONGLONG> g_askUntil{0};
// A device is lost before it can be reset, and a game may have work of its own to do when it hears of the loss: Fallout 3
// (0xD467E6) runs a list of functions then, and never at a device that only has to be reset. Its loop asks about every
// 50 ms.
constexpr ULONGLONG kLostForMs = 250;
std::atomic<ULONGLONG> g_lostUntil{0};

// Touched on the presenting thread only.
D3DPRESENT_PARAMETERS g_fullscreen{};
bool g_place = false;
HWND g_window = nullptr;
HWND g_picture = nullptr;
RECT g_monitor{};
D3DGAMMARAMP g_ramp{};
// Never destroyed with the process: Direct3D may not be there to let go of it by then.
d3d9_gamma::Pass* g_brightness = nullptr;
bool g_saidNotPlaced = false;
bool g_noBrightness = false;

void SayGivenUp(const char* why) {
    log::Line("display: the game stays in exclusive fullscreen, where Alt+Tab may not work: %s", why);
}

HINSTANCE ThisModule() {
    HMODULE module = nullptr;
    borderless::Win32(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, kClass, &module), "GetModuleHandleEx");
    return module;
}

// The backend asks as well, and what it hears the game does not. Another program's hook may stand between the two, so any
// other module counts as the game. In a test all of it is one.
bool FromTheGame(void* caller) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const wchar_t*>(caller), &module);
    return module != ThisModule() || module == GetModuleHandleW(nullptr);
}

HRESULT STDMETHODCALLTYPE Test(IDirect3DDevice9* device) noexcept {
    void* const caller = _ReturnAddress();
    const HRESULT hr = g_test(device);
    if (hr != D3D_OK || device != g_device || g_state != State::Asking) return hr;
    const ULONGLONG now = GetTickCount64();
    if (now < g_askUntil && FromTheGame(caller)) {
        ULONGLONG unheard = 0;
        g_lostUntil.compare_exchange_strong(unheard, now + kLostForMs);
    }
    // A game that has heard that its device is lost draws nothing until it has reset it, so that is not taken back.
    if (const ULONGLONG lostUntil = g_lostUntil) return now < lostUntil ? D3DERR_DEVICELOST : D3DERR_DEVICENOTRESET;
    if (now < g_askUntil) return D3DERR_DEVICELOST;
    State asking = State::Asking;
    if (g_state.compare_exchange_strong(asking, State::Off)) SayGivenUp("it did not ask after its device");
    return hr;
}

void STDMETHODCALLTYPE SetGammaRamp(IDirect3DDevice9* device, UINT chain, DWORD flags, const D3DGAMMARAMP* ramp) noexcept {
    if (device == g_device && chain == 0 && ramp) g_ramp = d3d9_gamma::Meant(*ramp);
    g_setGammaRamp(device, chain, flags, ramp);
}

// `p` is the game's own copy, so its later Resets ask for a window too.
void BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* p) {
    if (device != g_device) return;
    delete std::exchange(g_brightness, nullptr);
    State asking = State::Asking;
    if (g_state.compare_exchange_strong(asking, State::Switching)) g_fullscreen = *p;
    if (const State state = g_state; state == State::Switching || state == State::Window) borderless::AsWindow(*p);
}

// A game may take a Reset of its own that failed for one that worked, so it is not left to try again.
bool AfterReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* p, HRESULT result) {
    if (device != g_device) return false;
    const State state = g_state;
    if (state != State::Switching && state != State::Window) return false;
    if (SUCCEEDED(result)) {
        g_state = State::Window;
        g_place = true;
        return false;
    }
    if (state == State::Window) return false;
    p->Windowed = g_fullscreen.Windowed;
    p->FullScreen_RefreshRateInHz = g_fullscreen.FullScreen_RefreshRateInHz;
    p->PresentationInterval = g_fullscreen.PresentationInterval;
    g_state = State::Off;
    char why[80];
    std::snprintf(why, sizeof why, "its device could not be reset into a window (0x%08lX)", static_cast<unsigned long>(result));
    SayGivenUp(why);
    return true;
}

D3DPRESENT_PARAMETERS Now(IDirect3DDevice9* device) {
    IDirect3DSwapChain9* chain = nullptr;
    D3DPRESENT_PARAMETERS p{};
    if (FAILED(device->GetSwapChain(0, &chain))) throw std::runtime_error("the device has no swap chain");
    const HRESULT hr = chain->GetPresentParameters(&p);
    chain->Release();
    if (FAILED(hr)) throw std::runtime_error("the swap chain does not say how it presents");
    return p;
}

HWND WindowOf(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& p) {
    if (p.hDeviceWindow) return p.hDeviceWindow;
    D3DDEVICE_CREATION_PARAMETERS created{};
    if (FAILED(device->GetCreationParameters(&created)) || !created.hFocusWindow) throw std::runtime_error("the device has no window");
    return created.hFocusWindow;
}


// A swap chain that discards can only fill the window it presents to, so a picture with bars beside it
// has a window of its own. Disabled, it leaves the mouse to the game's.
void PlacePicture(const RECT& at) {
    if (!g_picture) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = ThisModule();
        wc.lpszClassName = kClass;
        borderless::Win32(RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "RegisterClassEx");
        borderless::SetLong(g_window, GWL_STYLE, GetWindowLongPtrW(g_window, GWL_STYLE) | WS_CLIPCHILDREN, "SetWindowLongPtr (clip children)");
        g_picture = CreateWindowExW(WS_EX_NOPARENTNOTIFY, kClass, L"", WS_CHILD | WS_VISIBLE | WS_DISABLED, at.left, at.top, at.right - at.left,
                                    at.bottom - at.top, g_window, nullptr, wc.hInstance, nullptr);
        borderless::Win32(g_picture != nullptr, "CreateWindowEx");
        return;
    }
    borderless::Win32(SetWindowPos(g_picture, nullptr, at.left, at.top, at.right - at.left, at.bottom - at.top, SWP_NOACTIVATE | SWP_NOZORDER), "SetWindowPos (the picture)");
}

// The desktop's own size may change while the game runs. A monitor that has just gone says nothing.
bool MonitorChanged() {
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    return GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &m) && !EqualRect(&m.rcMonitor, &g_monitor);
}

void Place(IDirect3DDevice9* device) {
    const D3DPRESENT_PARAMETERS p = Now(device);
    const HWND window = WindowOf(device, p);
    // A window belongs to the thread that made it, and one inside the game's has to last as long. A minimised
    // one has no size to put the picture in.
    if (GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId() || IsIconic(window)) return;
    g_place = false;
    if (window != g_window) g_picture = nullptr;
    g_window = window;
    const RECT monitor = g_monitor = borderless::Cover(window, borderless::MonitorOf(device));
    RECT client{};
    borderless::Win32(GetClientRect(window, &client), "GetClientRect");
    const RECT at = borderless::Letterbox(client.right, client.bottom, p.BackBufferWidth, p.BackBufferHeight);
    if (!EqualRect(&at, &client)) {
        PlacePicture(at);
    } else if (g_picture) {
        DestroyWindow(g_picture);
        g_picture = nullptr;
    }
    log::Line("display: the game's fullscreen %u x %u is a borderless window over its monitor (%ld,%ld %ld x %ld), the picture at %ld,%ld %ld x %ld",
              p.BackBufferWidth, p.BackBufferHeight, monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top, at.left, at.top,
              at.right - at.left, at.bottom - at.top);
}

}  // namespace

void Start(IDirect3DDevice9* device) { Start(device, Now(device)); }

void Start(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& now, ULONGLONG askForMs) {
    if (now.Windowed) {
        log::Line("display: the game is in a window (%u x %u), and is left as it is", now.BackBufferWidth, now.BackBufferHeight);
        return;
    }
    void** const table = *reinterpret_cast<void***>(device);
    void* const test = table[kTestCooperativeLevelSlot];
    if (g_testAt && g_testAt != test) throw std::logic_error("a second kind of Direct3D 9 device to take out of fullscreen");
    if (!g_testAt) {
        void* const ramp = table[kSetGammaRampSlot];
        cameraunlock::hooks::InitializeHooksOrThrow();
        cameraunlock::hooks::CreateHookOrThrow(test, reinterpret_cast<void*>(&Test), &g_test, "IDirect3DDevice9::TestCooperativeLevel");
        cameraunlock::hooks::CreateHookOrThrow(ramp, reinterpret_cast<void*>(&SetGammaRamp), &g_setGammaRamp, "IDirect3DDevice9::SetGammaRamp");
        cameraunlock::hooks::EnableHookOrThrow(test, "IDirect3DDevice9::TestCooperativeLevel");
        cameraunlock::hooks::EnableHookOrThrow(ramp, "IDirect3DDevice9::SetGammaRamp");
        g_testAt = test;
    }
    d3d9_reset::Listen(device, &BeforeReset);
    d3d9_reset::ListenAfter(&AfterReset);
    D3DGAMMARAMP ramp{};
    device->GetGammaRamp(0, &ramp);
    g_ramp = d3d9_gamma::Meant(ramp);
    g_place = g_noBrightness = g_saidNotPlaced = false;
    g_lostUntil = 0;
    g_askUntil = GetTickCount64() + askForMs;
    g_device = device;
    g_state = State::Asking;
    log::Line("display: the game has the screen to itself at %u x %u; its device now says it is lost, for the game to reset it into a borderless window",
              now.BackBufferWidth, now.BackBufferHeight);
}

HWND Target(IDirect3DDevice9* device, HWND window) noexcept {
    if (device != g_device || g_state != State::Window) return window;
    try {
        if ((g_place || MonitorChanged()) && g_test(device) == D3D_OK) Place(device);
    } catch (const std::exception& e) {
        // The picture stays where it is.
        if (!std::exchange(g_saidNotPlaced, true))
            log::Line("display: the game is out of exclusive fullscreen, but its window could not be put over the monitor: %s", e.what());
    }
    return g_picture && !window ? g_picture : window;
}

void Brighten(IDirect3DDevice9* device) noexcept {
    if (device != g_device || g_state != State::Window || g_noBrightness || d3d9_gamma::Plain(g_ramp)) return;
    if (g_test(device) != D3D_OK) return;
    try {
        if (!g_brightness) g_brightness = new d3d9_gamma::Pass(device);
        g_brightness->Draw(g_ramp);
    } catch (const std::exception& e) {
        delete std::exchange(g_brightness, nullptr);
        if (g_test(device) != D3D_OK) return;
        g_noBrightness = true;
        log::Line("display: the game's brightness setting does nothing in the borderless window: %s", e.what());
    }
}

}  // namespace uht::d3d9_borderless
