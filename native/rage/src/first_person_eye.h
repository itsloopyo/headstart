// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>

#include "camera_matrix.h"

// The game's own first-person camera, drawn from further back than the game
// puts it. The eye moves along the line of sight, so the sights of a raised gun
// stay lined up and a look down still turns about the head.
namespace uht::rage {

inline void StepBack(SharedView& view, double cm) {
    const cu::FVector ahead =
        cu::QuatRotateVec(cu::QuatFromEulerDeg(view.rotation.pitch, view.rotation.yaw, view.rotation.roll), {1, 0, 0});
    view.location.x -= ahead.X * cm;
    view.location.y -= ahead.Y * cm;
    view.location.z -= ahead.Z * cm;
}

// How much of the step back is on: eased over kEaseMs as first person comes and
// goes, so the eye does not jump, and off at once while a gate holds the view.
class StepBackEase {
public:
    static constexpr double kEaseMs = 250.0;

    double Share(bool firstPerson, bool held, std::uint64_t nowMs) {
        const double step = last_ && nowMs > last_ ? static_cast<double>(nowMs - last_) / kEaseMs : 0.0;
        last_ = nowMs;
        if (held) share_ = 0.0;
        else share_ = std::clamp(share_ + (firstPerson ? step : -step), 0.0, 1.0);
        return share_;
    }

private:
    double share_ = 0.0;
    std::uint64_t last_ = 0;
};

}  // namespace uht::rage
