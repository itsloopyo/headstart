// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <optional>

#include "stereo/d3d9_bridge.h"
#include "vr_publisher_d3d11.h"

namespace uht::vr {

// PublisherD3D11 for a game on Direct3D 9, whose pictures come to a Direct3D 11 device of our own first. What a call
// hands to the headset is therefore the frame of the call before. All of it is to be gone before the game resets its
// device.
class PublisherD3D9 {
public:
    struct Pictures {
        IDirect3DSurface9* screen = nullptr;
        // As Drawn::eyes and Drawn::together have them; none in a frame with no world.
        IDirect3DSurface9* eyes[2]{};
        // As Drawn::magnified.
        IDirect3DSurface9* magnified = nullptr;
        // As Drawn::reticle.
        IDirect3DSurface9* reticle = nullptr;
    };

    // Throws std::runtime_error naming what Direct3D refused, as Show does.
    PublisherD3D9(IDirect3DDevice9* device, D3D_DRIVER_TYPE on, const ViewReader& view, stereo::BridgeD3D9::Way way = stereo::BridgeD3D9::Way::Memory);

    // `drawn` has all of the frame but its pictures.
    void Show(const Drawn& drawn, const Pictures& pictures);

    IDirect3DDevice9* Device() const { return bridge_.Device(); }

private:
    stereo::BridgeD3D9 bridge_;
    PublisherD3D11 publisher_;
    std::optional<Drawn> onItsWay_;
};

}  // namespace uht::vr
