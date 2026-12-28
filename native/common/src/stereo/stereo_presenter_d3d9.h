// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <memory>
#include <optional>
#include <string>

#include "d3d9_bridge.h"
#include "stereo_d3d9.h"
#include "stereo_frames.h"
#include "stereo_pointer.h"
#include "stereo_share.h"
#include "stereo_window.h"

namespace uht::stereo {

// The 3D of a game on Direct3D 9 that draws its frame twice, in the order PresenterD3D11 has it: Begin where the frame is
// built, then Took for the left eye, the HUD and the right eye, or the HUD first, and Present packs the three. From Took
// on, each is on the thread that draws with the device. One for the process.
class PresenterD3D9 : public FramePlans {
public:
    enum class Step { Left, Hud, Right };

    // `bridgeOn` is what a picture for a window of ours or a headset is carried to.
    PresenterD3D9(std::wstring settingsFile, HudLayer hud, OutputWindow::PresentFn present, D3D_DRIVER_TYPE bridgeOn = D3D_DRIVER_TYPE_HARDWARE)
        : FramePlans(std::move(settingsFile), hud), window_(present), bridgeOn_(bridgeOn) {}
    ~PresenterD3D9();

    // Takes what the first render target has, of the device last presented, and clears it for the next step.
    void Took(Step step, int slot);

    // `eyes` has the left eye's picture on its left half and the right eye's on its right, `hud` the HUD drawn over
    // nothing. Just before Present, in place of the three steps. With `leftOnly` both eyes see the left one's.
    void TookAll(IDirect3DDevice9* device, IDirect3DSurface9* eyes, IDirect3DSurface9* hud, int slot, bool leftOnly = false);

    // Packs the frame into the picture about to be shown. Answers whether it drew the marker on it as well.
    // `screen` is how much of its back buffer the game draws in, at the top left, where that is not all.
    bool Present(IDirect3DDevice9* device, const view::Mark& mark, const std::optional<SIZE>& screen = {});

    // Lets go of everything held of Direct3D and of the screen and the mouse. The next Present starts afresh.
    void LetGo();

private:
    void Use(IDirect3DDevice9* device);

    std::unique_ptr<CompositorD3D9> compositor_;
    std::unique_ptr<BridgeD3D9> bridge_;
    int taken_ = 0;  // a bit for each of the frame's steps that has come
    int slot_ = 0;
    bool saidShown_ = false;
    PointerLayer pointer_;
    WideWindow window_;
    const D3D_DRIVER_TYPE bridgeOn_;
    std::unique_ptr<PictureShare> share_;
};

}  // namespace uht::stereo
