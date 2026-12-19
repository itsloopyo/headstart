// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>

#include <cameraunlock/camera/lean_clamp.h>

#include "camera_matrix.h"
#include "pose_applier.h"

// The game's own first-person camera, drawn from further back than the game
// puts it. The eye moves along the line of sight, so the sights of a raised gun
// stay lined up, and stops short of a wall behind it.
namespace uht::rage {

class StepBack {
public:
    // How long the step takes to come and go as first person does.
    static constexpr double kEaseMs = 250.0;

    StepBack(double cm, uht::view::LeanQuery walls) : cm_(cm), walls_(walls) {}

    // Moves `view` back. `cut`: the game cut to another camera, so the step is
    // whole or gone at once. `nowMs` is uht::NowMs.
    void Apply(SharedView& view, bool firstPerson, bool cut, bool collision, double nowMs) {
        const double gapMs = last_ > 0.0 ? std::max(0.0, nowMs - last_) : 0.0;
        last_ = nowMs;
        if (cut) share_ = firstPerson ? 1.0 : 0.0;
        else share_ = std::clamp(share_ + (firstPerson ? gapMs : -gapMs) / kEaseMs, 0.0, 1.0);
        if (cut) clamp_.Reset();
        if (share_ <= 0.0) return;
        const cu::FVector ahead =
            cu::QuatRotateVec(cu::QuatFromEulerDeg(view.rotation.pitch, view.rotation.yaw, view.rotation.roll), {1, 0, 0});
        const double cm = -cm_ * share_;
        cameraunlock::math::Vec3 step{static_cast<float>(ahead.X * cm), static_cast<float>(ahead.Y * cm),
                                      static_cast<float>(ahead.Z * cm)};
        if (collision) {
            clamp_.SetSettings({0.0f, uht::view::CollisionReleaseSmoothing()});
            step = clamp_.Apply({static_cast<float>(view.location.x), static_cast<float>(view.location.y),
                                 static_cast<float>(view.location.z)},
                                step, static_cast<float>(gapMs / 1000.0), walls_.query, walls_.context);
        }
        view.location.x += step.x;
        view.location.y += step.y;
        view.location.z += step.z;
    }

private:
    double cm_;
    uht::view::LeanQuery walls_;
    cameraunlock::camera::LeanClamp clamp_;
    double share_ = 0.0;
    double last_ = 0.0;
};

}  // namespace uht::rage
