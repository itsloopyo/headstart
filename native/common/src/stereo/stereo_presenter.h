// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>

#include <memory>
#include <string>

#include "aim_marker_overlay.h"
#include "stereo_d3d11.h"
#include "stereo_frames.h"
#include "stereo_pointer.h"
#include "stereo_share.h"
#include "stereo_window.h"

namespace uht::stereo {

// The 3D of a game on Direct3D 11 that draws its frame twice. In order:
//   1. Begin, where the frame is built. Nothing answered is no 3D this frame.
//   2. Took(Left): the game has drawn its scene, and none of its HUD.
//   3. Took(Hud): the HUD has been drawn over the nothing the call before left.
//   4. Took(Right): the scene has been drawn again, from Separation to the right.
//   (3 may come before 2, with the HUD drawn over nothing and the scene over all of the screen.)
//   5. Present packs the three.
// An engine that draws both eyes into one picture and its HUD into another hands them over in
// TookAll, just before Present, in place of 2 to 4.
// 2 to 5 run on the thread that owns the immediate context. A frame that reaches Present without
// them (a loading screen) is flat, and is still packed where the display splits the picture.
class PresenterD3D11 : public FramePlans {
public:
    enum class Step { Left, Hud, Right };

    // `present` shows a window of ours past the hook on Present.
    PresenterD3D11(std::wstring settingsFile, HudLayer hud, OutputWindow::PresentFn present, OutputWindow::Chain chain = OutputWindow::Chain::Copied)
        : FramePlans(std::move(settingsFile), hud), window_(present, chain) {}

    // Before the first Present there is nothing to take the picture with, and the call does nothing.
    void Took(Step step, int slot);

    // `eyes` has the left eye's picture on its left half and the right eye's on its right, `hud` the
    // HUD drawn over nothing. Neither is multisampled. `upsideDown` is eyes whose first row is their bottom one.
    // `behind` is what the HUD was drawn over where that was not nothing, as DrawBehind made it. `marked` is
    // eyes that were kNoScene before the game drew: left so, the frame has no scene, and `hud` is all of it.
    // `wiped` is a game that may have wiped `behind` before it drew its HUD.
    void TookAll(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* eyes, ID3D11Texture2D* hud, int slot, bool upsideDown = false,
                 ID3D11Texture2D* behind = nullptr, bool marked = false, bool wiped = false);

    // After Present, for the next frame's HUD to be drawn over: the last frame's left eye, with no cover. A
    // HUD that blurs what is behind it finds the scene there. Answers whether it is drawn.
    bool DrawBehind(ID3D11Texture2D* to);

    // Packs the frame into `screen`, or into the picture of our own that the display takes and one eye
    // into `screen`. Answers whether it drew the marker on `screen` as well.
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);

    // Lets go of everything held of Direct3D and of the screen and the mouse. The next Present starts afresh.
    void LetGo();

private:
    void Use(ID3D11Device* device, ID3D11DeviceContext* context);
    // Both eyes at full width, which no window of the game's size holds: for HeadStart's app, and in a window of ours.
    void ShowInHeadset(ShaderConstants constants);
    void ShowInWindow(const ShaderConstants& constants);

    // The render thread only.
    std::unique_ptr<CompositorD3D11> compositor_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    int taken_ = 0;  // a bit for each of the frame's steps that has come
    int slot_ = 0;
    bool upsideDown_ = false;
    bool behind_ = false, marked_ = false, wiped_ = false;
    bool saidShown_ = false;
    PointerLayer pointer_;
    WideWindow window_;
    std::unique_ptr<PictureShare> share_;
};

}  // namespace uht::stereo
