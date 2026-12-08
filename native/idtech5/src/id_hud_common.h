// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include "id_frame.h"
#include "pose_applier.h"

// What the reticle and marker hooks (id_reticle.cpp, id_markers.cpp) share:
// the performance counter they pace their logs and freshness checks by, and
// the tracked view they put the HUD under.
namespace uht::idt::hud {

inline LONGLONG Ticks() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

inline LONGLONG TicksPerSecond() {
    static const LONGLONG f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return q.QuadPart;
    }();
    return f;
}

// True at most once every `ms`, the first call included; `last` is the
// caller's own.
inline bool EveryMs(LONGLONG& last, LONGLONG ms) {
    const LONGLONG now = Ticks();
    if (last && now - last < TicksPerSecond() * ms / 1000) return false;
    last = now;
    return true;
}

// The last pose put on the game's view; false when it moves nothing or comes
// out malformed.
inline bool Track(const view::PoseApplier& applier, double cmPerUnit, const Vec3& origin, const Mat3& axis, Vec3& trackedOrigin,
                  Mat3& trackedAxis) {
    uht::Vec3 eye = ToShared(origin, cmPerUnit);
    uht::Rot rot = AxisToRot(axis);
    const uht::Vec3 cleanEye = eye;
    const uht::Rot cleanRot = rot;
    applier.ApplyLast(eye, rot);
    if (SamePose(eye, rot, cleanEye, cleanRot)) return false;
    trackedOrigin = FromShared(eye, cmPerUnit);
    trackedAxis = RotToAxis(rot);
    return Finite(trackedOrigin) && Orthonormal(trackedAxis);
}

}  // namespace uht::idt::hud
