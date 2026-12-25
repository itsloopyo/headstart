// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"
#include "unity_math.h"

namespace uht::unity {

// The canvases that the scene's own cameras draw (Screen Space - Camera). Unity puts such a one in front of its camera
// anew for each picture, so both eyes would see it in the same place: as far off as the horizon, and turning with the
// head in a headset. While a picture is drawn by hand they stand in the world, where they are put. The Mono host's
// Seams/SceneCanvases.cs.
class SceneCanvases {
public:
    // Says in the log what a build has no way to, and finds none there. `who` is what the log calls the feature.
    SceneCanvases(Runtime& rt, const Engine& engine, const StereoEngine& calls, const char* who);

    struct One {
        il::Object* canvas;
        il::Object* transform;
        il::Object* cam;
        // How far in front of its camera the game has it.
        float reach;
        // The first entry of its camera's projection in the picture the game itself had drawn, or in a headset as the game has it.
        float across = 1;
        // Which way is right in that picture, in the world.
        Vector3 right{};
        Vector3 localPosition{}, localScale{};
        Quaternion localRotation{0, 0, 0, 1};
    };

    void Find(const std::vector<il::Object*>& cams);
    // The camera is about to draw the game's own picture, with the head pose and the field of view it draws at on it.
    void Drawing(il::Object* cam);
    // Off their cameras until GiveBack, where they are.
    const std::vector<One>& Lift();
    void GiveBack();

    void SetScale(il::Object* transform, const Vector3& v) const { scaleSet_.On<void>(transform, v); }

private:
    Runtime& rt_;
    const Engine& engine_;
    const StereoEngine& calls_;
    il::Class* canvas_ = nullptr;
    const il::Method* worldCamera_ = nullptr;
    StaticMember findAll_, now_;
    EngineMember mode_, modeSet_, root_, reach_, scale_, scaleSet_;
    bool finds_ = false;

    float nextLook_ = 0;
    // What the game has loaded, as of the last time it was looked for.
    std::vector<il::Object*> loaded_;
    GcHold loadedHold_;
    std::vector<One> on_;
    std::vector<GcHold> holds_;
    bool lifted_ = false;
};

}  // namespace uht::unity
