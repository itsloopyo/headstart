// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "borderless.h"

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include <Windows.h>

#include "borderless_math.h"
#include "d3d_check.h"
#include "remaster_post.h"

namespace uht::obscure::borderless {
namespace {

namespace log = ::cameraunlock::logging;
namespace post = ::uht::obscure::remaster::post;
using post::OnRenderThread;

// IDirect3DDevice9's vtable slots.
constexpr std::size_t kTestCooperativeLevelSlot = 3;
constexpr std::size_t kResetSlot = 16;

// The game tests its device in BeginFrame (5A8CF0) and, when it is not fine,
// in its reset (5AD1F0), which resets only for D3DERR_DEVICENOTRESET. So the
// first lost report is followed by a Reset in the same frame; this many with
// no Reset means the game's path did not run.
constexpr int kMaxLostReports = 120;

using TestFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
TestFn g_test = nullptr;
ResetFn g_reset = nullptr;
IDirect3DDevice9* g_device = nullptr;
void (*g_beforeReset)() = nullptr;
void (*g_afterReset)() = nullptr;

// ObsCure tests, resets and presents its device from its main loop, on the
// thread that owns its window, so these are only touched there.
bool g_pending = false;
int g_lostReports = 0;
bool g_gaveUp = false;
// The device is in the borderless window g_window.
bool g_windowed = false;
HWND g_window = nullptr;
UINT g_width = 0, g_height = 0;
RECT g_loggedPicture{};
RECT g_loggedMonitor{};
// What the game asked for when it was first switched, for a Reset that has
// to go back to exclusive fullscreen.
D3DPRESENT_PARAMETERS g_fullscreen{};

void GiveUp(const char* why) {
    g_gaveUp = true;
    g_pending = false;
    log::Line("display: FAILED: ObsCure stays in exclusive fullscreen, so it holds the screen while it runs: %s", why);
}

D3DPRESENT_PARAMETERS Current(IDirect3DDevice9* d) {
    IDirect3DSwapChain9* chain = nullptr;
    Check(d->GetSwapChain(0, &chain), "GetSwapChain");
    D3DPRESENT_PARAMETERS p{};
    const HRESULT hr = chain->GetPresentParameters(&p);
    chain->Release();
    Check(hr, "GetPresentParameters");
    return p;
}

HWND WindowOf(IDirect3DDevice9* d, const D3DPRESENT_PARAMETERS& p) {
    if (p.hDeviceWindow) return p.hDeviceWindow;
    D3DDEVICE_CREATION_PARAMETERS c{};
    Check(d->GetCreationParameters(&c), "GetCreationParameters");
    return c.hFocusWindow;
}

std::string Hex(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

void Win32(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(GetLastError()));
}

// SetWindowLongPtr returns the old value, which may be 0, so a failure is
// told apart by the last error.
void SetLong(HWND w, int index, LONG_PTR value, const char* what) {
    SetLastError(0);
    Win32(SetWindowLongPtrW(w, index, value) != 0 || GetLastError() == 0, what);
}

// The window covers the monitor it is on, not topmost, with the picture
// letterboxed in it and black round it (the class's background, painted by
// DefWindowProc, which ObsCure's window procedure 546660 hands its paints to).
void Show(IDirect3DDevice9* d) {
    const D3DPRESENT_PARAMETERS p = Current(d);
    const HWND w = WindowOf(d, p);
    if (!w) throw std::runtime_error("the device has no window");
    // The adapter's own monitor: the window may still be where Direct3D put it
    // back after fullscreen, which need not be that monitor.
    D3DDEVICE_CREATION_PARAMETERS created{};
    Check(d->GetCreationParameters(&created), "GetCreationParameters");
    IDirect3D9* d3d = nullptr;
    Check(d->GetDirect3D(&d3d), "GetDirect3D");
    const HMONITOR monitor = d3d->GetAdapterMonitor(created.AdapterOrdinal);
    d3d->Release();
    if (!monitor) throw std::runtime_error("adapter " + std::to_string(created.AdapterOrdinal) + " has no monitor");
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    Win32(GetMonitorInfoW(monitor, &m), "GetMonitorInfo");
    const RECT& mon = m.rcMonitor;
    SetLong(w, GWL_STYLE, static_cast<LONG_PTR>(BorderlessStyle(static_cast<DWORD>(GetWindowLongPtrW(w, GWL_STYLE)))), "SetWindowLongPtr (style)");
    SetLong(w, GWL_EXSTYLE, static_cast<LONG_PTR>(BorderlessExStyle(static_cast<DWORD>(GetWindowLongPtrW(w, GWL_EXSTYLE)))),
            "SetWindowLongPtr (extended style)");
    SetLastError(0);
    Win32(SetClassLongPtrW(w, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(GetStockObject(BLACK_BRUSH))) != 0 || GetLastError() == 0,
          "SetClassLongPtr (background)");
    Win32(SetWindowPos(w, HWND_NOTOPMOST, mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top,
                       SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW),
          "SetWindowPos");
    RECT client{};
    Win32(GetClientRect(w, &client), "GetClientRect");
    const RECT picture = Letterbox(client.right, client.bottom, p.BackBufferWidth, p.BackBufferHeight);
    Win32(InvalidateRect(w, nullptr, TRUE), "InvalidateRect");
    const bool changed = !g_windowed || !EqualRect(&picture, &g_loggedPicture) || !EqualRect(&mon, &g_loggedMonitor);
    g_loggedPicture = picture;
    g_loggedMonitor = mon;
    g_window = w;
    g_width = p.BackBufferWidth;
    g_height = p.BackBufferHeight;
    g_windowed = true;
    if (!changed) return;
    const LONG pw = picture.right - picture.left, ph = picture.bottom - picture.top;
    const bool ownSize = static_cast<UINT>(pw) == p.BackBufferWidth && static_cast<UINT>(ph) == p.BackBufferHeight;
    log::Line("display: ObsCure's fullscreen %u x %u now runs in a borderless window over its monitor (%ld,%ld %ld x %ld, client %ld x %ld, "
              "window at %u dpi), the picture at %ld,%ld %s %ld x %ld",
              p.BackBufferWidth, p.BackBufferHeight, mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top, client.right,
              client.bottom, GetDpiForWindow(w), picture.left, picture.top, ownSize ? "at its own size," : "scaled to", pw, ph);
}

HRESULT STDMETHODCALLTYPE Test(IDirect3DDevice9* d) {
    const HRESULT hr = g_test(d);
    if (d != g_device || !g_pending || hr != D3D_OK) return hr;
    if (++g_lostReports <= kMaxLostReports) return D3DERR_DEVICENOTRESET;
    GiveUp(("the game did not reset its device after it was reported lost " + std::to_string(kMaxLostReports) + " times").c_str());
    return hr;
}

// The fields MakeWindowed changes, as the game first asked for them.
void BackToFullscreen(D3DPRESENT_PARAMETERS* p) {
    g_windowed = false;
    p->Windowed = g_fullscreen.Windowed;
    p->SwapEffect = g_fullscreen.SwapEffect;
    p->BackBufferCount = g_fullscreen.BackBufferCount;
    p->FullScreen_RefreshRateInHz = g_fullscreen.FullScreen_RefreshRateInHz;
    p->PresentationInterval = g_fullscreen.PresentationInterval;
}

// `p` is the game's own copy (display + 0x1F4), so once rewritten its later
// Resets, a mode picked in its options among them, ask for a window too.
HRESULT ResetGame(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) {
    if (g_beforeReset) g_beforeReset();
    g_pending = false;
    bool ours = false;
    if (TakesReset(g_gaveUp, g_windowed, p->Windowed)) {
        if (const char* why = WhyNotWindowed(*p)) {
            if (g_windowed) BackToFullscreen(p);
            GiveUp(why);
        } else {
            if (!g_windowed) g_fullscreen = *p;
            MakeWindowed(*p);
            ours = true;
        }
    }
    const HRESULT hr = g_reset(d, p);
    if (SUCCEEDED(hr)) {
        if (ours) Show(d);
        else log::Line("display: the game reset its device");
        if (g_afterReset) g_afterReset();
        return hr;
    }
    log::Line("display: the game's device Reset failed (HRESULT %s)", Hex(hr).c_str());
    if (!ours) return hr;
    // The game copes with a failed Reset only by showing a message box each
    // time round its loop (5AD36D), so the device goes back to what it asked for.
    BackToFullscreen(p);
    const HRESULT back = g_reset(d, p);
    if (SUCCEEDED(back) && g_afterReset) g_afterReset();
    GiveUp(("the device would not reset into a window (HRESULT " + Hex(hr) + "); resetting it back to exclusive fullscreen returned " +
            Hex(back))
               .c_str());
    return back;
}

HRESULT STDMETHODCALLTYPE Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) {
    if (d != g_device) return g_reset(d, p);
    HRESULT hr = E_FAIL;
    OnRenderThread("the device's Reset", [&] { hr = ResetGame(d, p); });
    return hr;
}

}  // namespace

void Start(IDirect3DDevice9* device, void (*beforeReset)(), void (*afterReset)()) {
    g_device = device;
    g_beforeReset = beforeReset;
    g_afterReset = afterReset;
    void** vtable = *reinterpret_cast<void***>(device);
    post::HookFromRenderThread(vtable[kTestCooperativeLevelSlot], reinterpret_cast<void*>(&Test), reinterpret_cast<void**>(&g_test),
                               "IDirect3DDevice9::TestCooperativeLevel");
    post::HookFromRenderThread(vtable[kResetSlot], reinterpret_cast<void*>(&Reset), reinterpret_cast<void**>(&g_reset),
                               "IDirect3DDevice9::Reset");
    const D3DPRESENT_PARAMETERS p = Current(device);
    if (p.Windowed) {
        log::Line("display: ObsCure runs in a window (%u x %u), left as it is", p.BackBufferWidth, p.BackBufferHeight);
        return;
    }
    if (const char* why = WhyNotWindowed(p)) {
        GiveUp(why);
        return;
    }
    g_pending = true;
    log::Line("display: ObsCure is in exclusive fullscreen at %u x %u; its device now reports itself lost, to have the game reset it "
              "into a borderless window",
              p.BackBufferWidth, p.BackBufferHeight);
}

std::optional<HRESULT> Present() {
    if (!g_windowed) return std::nullopt;
    HRESULT hr = D3D_OK;
    // The client is read each frame: a minimised window has none, and then nothing is shown.
    OnRenderThread("the borderless window's Present", [&hr] {
        RECT client{};
        Win32(GetClientRect(g_window, &client), "GetClientRect");
        const RECT picture = Letterbox(client.right, client.bottom, g_width, g_height);
        if (!IsRectEmpty(&picture)) hr = g_device->Present(nullptr, &picture, nullptr, nullptr);
    });
    return hr;
}

}  // namespace uht::obscure::borderless
