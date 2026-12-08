// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>

// The borderless window's arithmetic and flags, with no game or device in it.
namespace uht::obscure::borderless {

// Why a device that asks for exclusive fullscreen can't be shown through a
// copy swap chain in a window, or nullptr when it can.
inline const char* WhyNotWindowed(const D3DPRESENT_PARAMETERS& p) {
    if (p.MultiSampleType != D3DMULTISAMPLE_NONE) return "the game asks for a multisampled back buffer, which a copy swap chain can't have";
    if (p.BackBufferCount > 1) return "the game asks for more than one back buffer, which a copy swap chain can't have";
    return nullptr;
}

// Whether a Reset is put in the window: one asking for exclusive fullscreen,
// and every one after the device is in the window (the game's later Resets,
// a mode picked in its options among them), until the switch was given up.
inline bool TakesReset(bool gaveUp, bool inWindow, BOOL askedWindowed) { return !gaveUp && (inWindow || !askedWindowed); }

// The game's present parameters as a window: the back buffer keeps the
// game's size and format, and a copy swap chain lets Present place the
// picture in part of the window.
inline void MakeWindowed(D3DPRESENT_PARAMETERS& p) {
    p.Windowed = TRUE;
    p.FullScreen_RefreshRateInHz = 0;
    p.SwapEffect = D3DSWAPEFFECT_COPY;
    p.BackBufferCount = 1;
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

}  // namespace uht::obscure::borderless
