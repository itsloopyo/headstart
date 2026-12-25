// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "aim_marker_overlay.h"
#include "stereo_d3d11.h"
#include "stereo_math.h"
#include "stereo_pointer.h"
#include "stereo_settings.h"
#include "stereo_share.h"
#include "stereo_window.h"

namespace uht::stereo {

// What a game's HUD layer holds, which is the engine's to say.
struct HudLayer {
    // The game blends in linear light (Unity's Linear colour space).
    bool linear = false;
    // The game's UI writes its cover times itself into alpha, as a (source alpha, 1 - source alpha) blend does.
    bool alphaSquared = false;
};

// One frame's 3D, decided on the thread that builds the frame.
struct Plan {
    Depth depth;
    int slot = 0;
    // The disparity of the HUD, for a part of it that is drawn with the scene, once for each eye.
    double hud = 0;
};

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
class PresenterD3D11 {
public:
    enum class Step { Left, Hud, Right };
    // How many frames may be built before the first of them is shown.
    static constexpr int kSlots = 4;

    // `present` shows a window of ours past the hook on Present.
    PresenterD3D11(std::wstring settingsFile, HudLayer hud, OutputWindow::PresentFn present)
        : settings_(std::move(settingsFile)), present_(present), hud_(hud) {}

    // From the next frame on. A backend that learns it only once the game draws starts with a guess.
    void HudWrites(HudLayer hud);

    // Whether the player has 3D or VR on and nothing has failed. Any thread.
    bool Wanted();
    // Whether the player has VR on. Any thread.
    bool VrOn();

    // `screenAt` is the game's own distance to what sits on the screen, before the player's PopOut.
    // Nothing is answered before the first Present either, so have that called as soon as 3D is Wanted,
    // nor once kUnpresented frames have been planned with no Present after them.
    std::optional<Plan> Begin(double screenAt);

    // Where the crosshair is in this frame's left picture, 0 to 1 from the top left, and how far off
    // what it is on is. Answers the frame's depth, which is eased for something close. Without the
    // call the crosshair is as deep as the rest of the HUD.
    Depth AimAt(int slot, float x, float y, double distance);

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

    // Why 3D went off for good in this process, once something Direct3D refused; empty while it has not.
    std::string Failure();
    // That, from a step of the caller's own.
    void Fail(const std::string& why);

    // Lets go of everything held of Direct3D and of the screen and the mouse. The next Present starts afresh.
    void LetGo();

private:
    struct Frame {
        Settings settings;
        Depth depth;
        HudLayer hud;
        bool aimed = false;
        float aimX = 0, aimY = 0;
        double aimDistance = 0;
    };
    void Use(ID3D11Device* device, ID3D11DeviceContext* context);
    void DrawPointer(ShaderConstants& constants);
    // Both eyes at full width, which no window of the game's size holds: for HeadStart's app, and in a window of ours.
    void ShowInHeadset(ShaderConstants constants);
    void ShowInWindow(const ShaderConstants& constants);

    SettingsWatch settings_;
    const OutputWindow::PresentFn present_;

    std::mutex lock_;  // guards the three below, which the frame's thread writes and the render thread reads
    Frame frames_[kSlots];
    std::string failure_;
    HudLayer hud_;

    // Frames planned since the last Present. Without one there is nobody to pack the pictures, and the
    // game would show its own torn apart: it may have made a swap chain that the overlay does not know.
    static constexpr int kUnpresented = 30;
    std::atomic<int> unpresented_{kUnpresented};

    // The frame's thread only.
    int next_ = 0;
    AimDistance aim_;
    ULONGLONG aimedAt_ = 0;

    // The render thread only.
    std::unique_ptr<CompositorD3D11> compositor_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    int taken_ = 0;  // a bit for each of the frame's steps that has come
    int slot_ = 0;
    bool upsideDown_ = false;
    bool behind_ = false, marked_ = false, wiped_ = false;
    bool saidShown_ = false;
    HCURSOR pointer_ = nullptr;
    PointerImage pointerImage_;
    std::unique_ptr<OutputWindow> window_;
    ULONGLONG lookAgain_ = 0;
    bool saidFullScreen_ = false;
    std::unique_ptr<PictureShare> share_;
};

// The packing the game's own window gets.
Packing WindowPacking(const Settings& settings);

}  // namespace uht::stereo
