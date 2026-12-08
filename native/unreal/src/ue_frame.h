// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// The shared view frame is Unreal's own, so crossing it is a copy.
namespace uht::ue_frame {

inline Vec3 In(const cameraunlock::unreal::FVector& v) { return {v.X, v.Y, v.Z}; }
inline Rot In(const cameraunlock::unreal::FRotator& r) { return {r.Pitch, r.Yaw, r.Roll}; }
inline cameraunlock::unreal::FVector Out(const Vec3& v) { return {v.x, v.y, v.z}; }
inline cameraunlock::unreal::FRotator Out(const Rot& r) { return {r.pitch, r.yaw, r.roll}; }

}  // namespace uht::ue_frame
