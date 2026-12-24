// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "runtime.h"
#include "stereo/stereo_presenter.h"
#include "stereo_engine.h"
#include "stereo_screen12.h"

namespace uht::unity {

// Where a frame's three pictures come from: the game's own back buffer. On Direct3D 11 the presenter copies
// and clears it on the render thread; on Direct3D 12 StereoScreen12 does. In the built-in pipeline a camera
// of ours that draws nothing sits after the scene's cameras and before the HUD's, and there the scene is
// taken and cleared, so the HUD is drawn over nothing. A scriptable pipeline has no place for it and says
// itself when its cameras are done.
class StereoPictures {
public:
    using Step = stereo::PresenterD3D11::Step;

    // Make one. `renderer` is Unity's name for the graphics API the game draws with.
    StereoPictures(Runtime& rt, const StereoEngine& engine, const std::string& renderer);
    // Why the pictures cannot be taken in this game; empty when they can.
    const std::string& Refused() const { return refused_; }

    // Whether the player has 3D or VR on, and nothing of it has failed.
    bool Wanted() const;
    // Before the first Begin: our hook on Present goes in, for the renderer view::StartAimMarker named.
    void Show();
    // This frame in 3D; nothing until a frame has gone through that hook.
    std::optional<stereo::Plan> Begin(double screenM);
    void HudWrites(stereo::HudLayer hud);
    stereo::Depth AimAt(int slot, float x, float y, double distance);

    // The built-in pipeline: this frame's scene is taken at camera depth `depth`, before `hud` draw.
    void SplitAt(float depth, const std::vector<il::Object*>& hud);
    // Whether `cam` is our own, which draws where the scene is done.
    bool Splits(il::Object* cam) const { return cam == split_; }
    // Between two frames the HUD's cameras are as the game set them.
    void GiveBack();
    // No frame in 3D: our camera does not draw.
    void Rest();

    // What is on the screen where the game thread is now is `step` of `slot`'s frame.
    void Take(Step step, int slot);
    // A frame Begin has planned gets no pictures.
    void Flat() const;
    // The player has switched 3D off, or it has failed: the textures it draws by go.
    void LetGo();

private:
    Runtime& rt_;
    const StereoEngine& engine_;
    std::string refused_;
    // Null on Direct3D 11.
    std::unique_ptr<StereoScreen12> screen12_;
    il::Object* split_ = nullptr;
    GcHold splitHold_;
    bool splitOn_ = false;
    // HUD cameras whose HDR was on: an HDR buffer has no alpha, so their layer would have no cover.
    struct Hdr {
        il::Object* cam;
        GcHold hold;
    };
    std::vector<Hdr> hdr_;
};

}  // namespace uht::unity
