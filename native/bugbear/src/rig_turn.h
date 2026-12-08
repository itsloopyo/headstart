// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/camera/head_bones.h>
#include "pose.h"
#include "profile.h"

namespace uht::bugbear::head {

namespace head_bones = ::cameraunlock::camera::head_bones;

// The tracked head's turn, held to a neck's limits, in the rig's model axes.
// The shared turn is laid out forward, right, up; `frame` says where each of
// those runs in the rig, and a frame that is not mirrored carries a rotation's
// axis the same way it carries a vector.
inline ::cameraunlock::unreal::FQuat4d RigTurn(const profile::Head& frame, const pose::HeadPose& pose) {
    const ::cameraunlock::unreal::FQuat4d q = head_bones::WorldTurn(0, pose.yaw, pose.pitch, pose.roll, 1.0);
    double v[3] = {0, 0, 0};
    v[frame.forward.index] += frame.forward.sign * q.X;
    v[frame.right.index] += frame.right.sign * q.Y;
    v[frame.up.index] += frame.up.sign * q.Z;
    return {v[0], v[1], v[2], q.W};
}

}  // namespace uht::bugbear::head
