// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <cstdio>
#include <stdexcept>
#include <string>

namespace uht::stereo::d3d9 {

inline void Check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("3D: Direct3D 9's ") + what + " failed with " + code);
}

// Lost, or back and not reset yet. Nothing drawn with it then is seen, and it gives no picture. Not a fault: the player
// has only left a game that has the screen to itself.
inline bool Lost(IDirect3DDevice9* device) {
    // An Ex device answers TestCooperativeLevel with D3D_OK whatever has become of it.
    Microsoft::WRL::ComPtr<IDirect3DDevice9Ex> ex;
    const HRESULT is = SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&ex))) ? ex->CheckDeviceState(nullptr) : device->TestCooperativeLevel();
    return is == D3DERR_DEVICELOST || is == D3DERR_DEVICENOTRESET || is == D3DERR_DEVICEHUNG;
}

// The HUD's layer says in its alpha how much of the scene it covers. Two bits of it are too few to.
inline void RefuseWithoutAlpha(IDirect3DSurface9* target) {
    D3DSURFACE_DESC desc;
    Check(target->GetDesc(&desc), "GetDesc (the game's picture)");
    if (desc.Format == D3DFMT_A8R8G8B8 || desc.Format == D3DFMT_A16B16G16R16F) return;
    throw std::runtime_error("3D: the game draws its HUD into a picture without an alpha of 8 bits or more (D3DFORMAT " + std::to_string(desc.Format) + ")");
}

}  // namespace uht::stereo::d3d9
