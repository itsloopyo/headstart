// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include "borderless_window.h"

// What ObsCure's borderless window needs of its device, with no game in it.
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
    ::uht::borderless::AsWindow(p);
    p.SwapEffect = D3DSWAPEFFECT_COPY;
    p.BackBufferCount = 1;
}

using ::uht::borderless::BorderlessExStyle;
using ::uht::borderless::BorderlessStyle;
using ::uht::borderless::Letterbox;

}  // namespace uht::obscure::borderless
