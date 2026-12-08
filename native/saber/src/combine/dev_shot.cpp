// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/dev_shot.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "combine/dev_shot_file.h"

namespace uht::saber::combine::dev {
namespace {

namespace log = cameraunlock::logging;

using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
Present_t g_present = nullptr;
ShotRequests g_requests;

// The frame rate over each 10 s of presents, and the longest frame in it.
constexpr double kRateSeconds = 10.0;
using Clock = std::chrono::steady_clock;
Clock::time_point g_window_start{};
Clock::time_point g_last_present{};
unsigned g_window_frames = 0;
double g_longest_ms = 0.0;

void CountFrame() {
    const Clock::time_point now = Clock::now();
    if (g_window_frames == 0) {
        g_window_start = now;
    } else {
        const double ms = std::chrono::duration<double, std::milli>(now - g_last_present).count();
        if (ms > g_longest_ms) g_longest_ms = ms;
    }
    g_last_present = now;
    ++g_window_frames;
    const double seconds = std::chrono::duration<double>(now - g_window_start).count();
    if (seconds < kRateSeconds) return;
    log::Line("dev: %.1f fps over %.1f s, longest frame %.1f ms", (g_window_frames - 1) / seconds, seconds, g_longest_ms);
    g_window_frames = 0;
    g_longest_ms = 0.0;
}

void Release(IUnknown* p) {
    if (p) p->lpVtbl->Release(p);
}

// The back buffer as a 24-bit BMP, from an X8R8G8B8 or A8R8G8B8 surface.
void Save(IDirect3DDevice9* dev, const std::wstring& path) {
    IDirect3DSurface9 *bb = nullptr, *resolved = nullptr, *sys = nullptr;
    if (FAILED(dev->lpVtbl->GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) {
        log::Line("dev: GetBackBuffer failed");
        return;
    }
    D3DSURFACE_DESC d{};
    bb->lpVtbl->GetDesc(bb, &d);
    IDirect3DSurface9* source = bb;
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE &&
        SUCCEEDED(dev->lpVtbl->CreateRenderTarget(dev, d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                  &resolved, nullptr))) {
        dev->lpVtbl->StretchRect(dev, bb, nullptr, resolved, nullptr, D3DTEXF_NONE);
        source = resolved;
    }
    D3DLOCKED_RECT lr{};
    HRESULT hr = dev->lpVtbl->CreateOffscreenPlainSurface(dev, d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr);
    if (SUCCEEDED(hr)) hr = dev->lpVtbl->GetRenderTargetData(dev, source, sys);
    if (SUCCEEDED(hr)) hr = sys->lpVtbl->LockRect(sys, &lr, nullptr, D3DLOCK_READONLY);
    if (SUCCEEDED(hr)) {
        // Copied out first, so the surface is not held locked while the file is written.
        const auto* bits = static_cast<const std::uint8_t*>(lr.pBits);
        const std::vector<std::uint8_t> pixels(bits, bits + static_cast<std::size_t>(lr.Pitch) * d.Height);
        sys->lpVtbl->UnlockRect(sys);
        const bool written = WriteBmp(path, pixels.data(), static_cast<unsigned>(lr.Pitch), d.Width, d.Height, true);
        if (written)
            log::Line("dev: saved the back buffer (%ux%u, format %d) to %ls", d.Width, d.Height, static_cast<int>(d.Format),
                      path.c_str());
    } else {
        log::Line("dev: reading the back buffer failed (0x%08lx)", static_cast<unsigned long>(hr));
    }
    Release(reinterpret_cast<IUnknown*>(sys));
    Release(reinterpret_cast<IUnknown*>(resolved));
    Release(reinterpret_cast<IUnknown*>(bb));
}

HRESULT STDMETHODCALLTYPE PresentDetour(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    if (const std::optional<std::wstring> path = g_requests.Poll()) Save(dev, *path);
    CountFrame();
    return g_present(dev, a, b, w, r);
}

// Every Direct3D 9 device in the process runs one Present, so a throwaway
// device on a hidden window gives its address.
void* PresentAddress() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtSaberDevShot9";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return nullptr;
    void* present = nullptr;
    if (IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION)) {
        D3DPRESENT_PARAMETERS pp{};
        pp.BackBufferWidth = 64;
        pp.BackBufferHeight = 64;
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_UNKNOWN;
        pp.hDeviceWindow = hwnd;
        IDirect3DDevice9* device = nullptr;
        HRESULT hr = d3d->lpVtbl->CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                               D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device);
        if (FAILED(hr)) {
            log::Line("dev: a throwaway HAL device was refused (0x%08lx), so a null reference one is made",
                      static_cast<unsigned long>(hr));
            hr = d3d->lpVtbl->CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, hwnd,
                                           D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device);
        }
        if (SUCCEEDED(hr)) {
            present = reinterpret_cast<void*>(device->lpVtbl->Present);
            device->lpVtbl->Release(device);
        } else {
            log::Line("dev: no throwaway device (0x%08lx)", static_cast<unsigned long>(hr));
        }
        d3d->lpVtbl->Release(d3d);
    }
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return present;
}

}  // namespace

void StartShots() {
    g_requests.Start();
    void* target = PresentAddress();
    if (!target) {
        log::Line("dev: no throwaway Direct3D 9 device, so no shots and no frame rate");
        return;
    }
    HookPresent(target, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present));
}

}  // namespace uht::saber::combine::dev
