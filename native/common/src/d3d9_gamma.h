// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

// A game's brightness setting, set with IDirect3DDevice9::SetGammaRamp, which Direct3D 9 only heeds for a
// game that has the screen to itself.
namespace uht::d3d9_gamma {

// The ramp that changes nothing.
bool Plain(const D3DGAMMARAMP& ramp);

// `ramp`, or the plain one in place of a ramp that has nothing above 255 of its 65535. A device that was never given a
// ramp answers one that goes from 0 to 255 (New Vegas): drawn with, it is black.
D3DGAMMARAMP Meant(const D3DGAMMARAMP& ramp);

// Puts the back buffer through a ramp. Leaves the device as it found it. A call Direct3D refuses throws
// std::runtime_error. It is to be gone before the device is reset.
class Pass {
public:
    explicit Pass(IDirect3DDevice9* device);
    void Draw(const D3DGAMMARAMP& ramp);

private:
    void Fill(const D3DGAMMARAMP& ramp);

    IDirect3DDevice9* device_;
    Microsoft::WRL::ComPtr<IDirect3DPixelShader9> shader_;
    Microsoft::WRL::ComPtr<IDirect3DStateBlock9> state_;
    Microsoft::WRL::ComPtr<IDirect3DTexture9> ramp_, picture_;
    D3DGAMMARAMP filled_{};
};

}  // namespace uht::d3d9_gamma
