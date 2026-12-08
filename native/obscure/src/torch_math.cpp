// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>

#include "look.h"
#include "torch.h"

namespace uht::obscure::torch {

V3 Turned(const V3& base, const pose::HeadPose& head, double multiplier, bool worldSpaceYaw) {
    const double n = std::sqrt(base.x * base.x + base.y * base.y + base.z * base.z);
    const look::Look along{std::atan2(base.y, base.x), std::asin(std::clamp(base.z / n, -1.0, 1.0))};
    Vec3 eye{};
    Rot clean{};
    ToShared(look::At({}, along), 1.0, eye, clean);
    pose::HeadPose turn = pose::Scaled(head, static_cast<float>(multiplier));
    turn.x = turn.y = turn.z = 0;
    return FromShared(eye, pose::ApplyRotation(clean, turn, worldSpaceYaw), 1.0).forward;
}

}  // namespace uht::obscure::torch
