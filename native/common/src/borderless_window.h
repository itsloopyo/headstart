// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

// A Direct3D 9 game's exclusive fullscreen shown in a borderless window over its monitor: the window's
// flags and arithmetic, and putting it there.
namespace uht::borderless {

// The present parameters of a fullscreen device as those of a window. The back buffer keeps its size,
// format and samples.
inline void AsWindow(D3DPRESENT_PARAMETERS& p) {
    p.Windowed = TRUE;
    p.FullScreen_RefreshRateInHz = 0;
    // A windowed device takes no interval but these three.
    if (p.PresentationInterval != D3DPRESENT_INTERVAL_DEFAULT && p.PresentationInterval != D3DPRESENT_INTERVAL_ONE &&
        p.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE)
        p.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
}

// No caption, frame or system menu: a popup the size it is put at.
inline DWORD BorderlessStyle(DWORD style) {
    return (style & ~static_cast<DWORD>(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) | WS_POPUP;
}

// Not topmost, so other windows can come over it, and no edges.
inline DWORD BorderlessExStyle(DWORD ex) {
    return ex & ~static_cast<DWORD>(WS_EX_TOPMOST | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_DLGMODALFRAME);
}

// Where a back buffer of `width` x `height` goes in a client area of
// `clientWidth` x `clientHeight`: as large as fits with its shape kept,
// centred; empty for an empty client (a minimised window).
inline RECT Letterbox(LONG clientWidth, LONG clientHeight, UINT width, UINT height) {
    const double scale = (std::min)(static_cast<double>(clientWidth) / width, static_cast<double>(clientHeight) / height);
    const LONG w = (std::min)(clientWidth, static_cast<LONG>(std::lround(width * scale)));
    const LONG h = (std::min)(clientHeight, static_cast<LONG>(std::lround(height * scale)));
    const LONG left = (clientWidth - w) / 2, top = (clientHeight - h) / 2;
    return {left, top, left + w, top + h};
}

inline void Win32(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(GetLastError()));
}

// SetWindowLongPtr returns the old value, which may be 0. The last error does not tell a failure apart then:
// another program's hook on the call may leave one.
inline void SetLong(HWND w, int index, LONG_PTR value, const char* what) {
    Win32(SetWindowLongPtrW(w, index, value) != 0 || (GetWindowLongPtrW(w, index) & value) == value, what);
}

// Puts `w` over all of `monitor`, not topmost, with black where nothing is drawn (the class's
// background, for a window procedure that leaves its paints to DefWindowProc). Answers the monitor's area.
inline RECT Cover(HWND w, HMONITOR monitor) {
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    Win32(GetMonitorInfoW(monitor, &m), "GetMonitorInfo");
    const RECT& mon = m.rcMonitor;
    SetLong(w, GWL_STYLE, static_cast<LONG_PTR>(BorderlessStyle(static_cast<DWORD>(GetWindowLongPtrW(w, GWL_STYLE)))), "SetWindowLongPtr (style)");
    SetLong(w, GWL_EXSTYLE, static_cast<LONG_PTR>(BorderlessExStyle(static_cast<DWORD>(GetWindowLongPtrW(w, GWL_EXSTYLE)))),
            "SetWindowLongPtr (extended style)");
    const auto black = reinterpret_cast<LONG_PTR>(GetStockObject(BLACK_BRUSH));
    Win32(SetClassLongPtrW(w, GCLP_HBRBACKGROUND, black) != 0 || static_cast<LONG_PTR>(GetClassLongPtrW(w, GCLP_HBRBACKGROUND)) == black,
          "SetClassLongPtr (background)");
    Win32(SetWindowPos(w, HWND_NOTOPMOST, mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top,
                       SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW),
          "SetWindowPos");
    Win32(InvalidateRect(w, nullptr, TRUE), "InvalidateRect");
    return mon;
}

// The monitor of the device's own adapter: the window may still be where Direct3D put it back after
// fullscreen, which need not be that monitor.
inline HMONITOR MonitorOf(IDirect3DDevice9* device) {
    D3DDEVICE_CREATION_PARAMETERS created{};
    IDirect3D9* d3d = nullptr;
    if (FAILED(device->GetCreationParameters(&created)) || FAILED(device->GetDirect3D(&d3d))) throw std::runtime_error("the device does not say what it was made on");
    const HMONITOR monitor = d3d->GetAdapterMonitor(created.AdapterOrdinal);
    d3d->Release();
    if (!monitor) throw std::runtime_error("adapter " + std::to_string(created.AdapterOrdinal) + " has no monitor");
    return monitor;
}

}  // namespace uht::borderless
