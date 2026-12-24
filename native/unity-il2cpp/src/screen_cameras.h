// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"

namespace uht::unity {

// The cameras that draw to the screen this frame, in the order they draw, and which of them are flat: the HUD's, or
// a background's. What is changed on them for a frame is put back by GiveBack. The Mono host's Seams/ScreenCameras.cs.
class ScreenCameras {
public:
    ScreenCameras(Runtime& rt, const Engine& engine, const StereoEngine& calls) : rt_(rt), engine_(engine), calls_(calls) {}

    // Reads them again, `ours` left out.
    void Collect(il::Object* ours);
    const std::vector<il::Object*>& All() const { return all_; }
    const std::vector<float>& Depths() const { return depths_; }
    const std::vector<bool>& Flat() const { return flat_; }
    // The cameras with depth draw one scene across the screen.
    bool OnePicture() const { return onePicture_; }

    // HUD cameras that draw between two of the scene's draw over the whole of it for this frame.
    void RaiseHud();
    // An HDR buffer has no alpha, so a HUD drawn into one would have no cover.
    void TakeOffHdr(il::Object* cam);
    // What the game has for itself between two frames.
    void GiveBack();

private:
    // With the depths the game has them at and ours.
    struct Raised {
        il::Object* cam;
        float depth;
        float over;
        GcHold hold;
    };
    struct Hdr {
        il::Object* cam;
        GcHold hold;
    };

    Runtime& rt_;
    const Engine& engine_;
    const StereoEngine& calls_;
    std::vector<il::Object*> all_;
    std::vector<float> depths_;
    std::vector<bool> flat_;
    GcHold hold_;
    bool onePicture_ = false;
    std::vector<Raised> raised_;
    std::vector<Hdr> hdr_;
};

}  // namespace uht::unity
