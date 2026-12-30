// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include "d3d9_check.h"

namespace uht::stereo::d3d9 {

// The game's render targets, its depth buffer and everything a state block holds.
class Saved {
public:
    Saved(IDirect3DDevice9* device, IDirect3DStateBlock9* state) : device_(device), state_(state) {
        Check(state->Capture(), "state block Capture");
        for (DWORD i = 0; i < kTargets; ++i) device->GetRenderTarget(i, &targets_[i]);
        device->GetDepthStencilSurface(&depth_);
    }
    ~Saved() {
        for (DWORD i = 0; i < kTargets; ++i)
            if (targets_[i] || i > 0) device_->SetRenderTarget(i, targets_[i].Get());
        device_->SetDepthStencilSurface(depth_.Get());
        // After the targets: setting the first one sets the viewport and the scissor to all of it.
        state_->Apply();
        // NVIDIA's driver goes on writing without the conversion that the block has just switched on again, until the state
        // changes: the sky, the first thing Left 4 Dead 2 draws, came out dark in its next frame.
        DWORD converts = FALSE;
        if (FAILED(device_->GetRenderState(D3DRS_SRGBWRITEENABLE, &converts))) return;
        device_->SetRenderState(D3DRS_SRGBWRITEENABLE, !converts);
        device_->SetRenderState(D3DRS_SRGBWRITEENABLE, converts);
    }
    Saved(const Saved&) = delete;
    Saved& operator=(const Saved&) = delete;

private:
    static constexpr DWORD kTargets = 4;
    IDirect3DDevice9* device_;
    IDirect3DStateBlock9* state_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> targets_[kTargets];
    Microsoft::WRL::ComPtr<IDirect3DSurface9> depth_;
};

}  // namespace uht::stereo::d3d9
