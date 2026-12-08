// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "view_types.h"

// Where the tracker's convention meets the shared view frame (view_types.h).
// The signs are the ones the fleet's UE mods settled in game
// (camera_boundary.cpp in Voices of the Void, Still Wakes the Deep and High on
// Life), not re-derived.
namespace uht::pose {

struct HeadPose {
    float yaw = 0, pitch = 0, roll = 0;  // degrees
    float x = 0, y = 0, z = 0;           // metres, the session's processed offset
};

inline bool Finite(const HeadPose& p) {
    return std::isfinite(p.yaw) && std::isfinite(p.pitch) && std::isfinite(p.roll) && std::isfinite(p.x) &&
           std::isfinite(p.y) && std::isfinite(p.z);
}

// worldSpaceYaw adds the pose to the view's angles, so yaw turns about world
// up and the horizon stays level on a pitched turn. Otherwise the head turns
// about the camera's own axes. Roll is negated either way: OpenTrack calls the
// other direction positive.
Rot ApplyRotation(const Rot& clean, const HeadPose& p, bool worldSpaceYaw);

// ApplyRotation worked on where the view points rather than on its angles, so
// it does not depend on how a camera's axes were split into angles, which near
// straight up or down is arbitrary. In world-space yaw the head's yaw turns
// about world up, its pitch about the view's own right and its roll about its
// forward; on a view with no roll that is ApplyRotation short of straight up or
// down. The head's pitch is not stopped there: the view goes on over, where
// ApplyRotation's stop holds it. A stop has to know which side of straight up
// the view is on, and a view swaying across it flips that.
Rot ApplyRotationOnAxes(const Rot& clean, const HeadPose& p, bool worldSpaceYaw);

// The yaw a lean on the horizon is laid along, read from the view's right
// rather than its forward, so it holds where the forward points straight up or
// down. A view with no roll gives its own yaw. On a pitched view with roll the
// right is turned off the forward's heading, and the lean follows the right.
double HorizonYaw(const Rot& clean);

// The eye offset in centimetres, along the clean camera's axes so a lean
// follows the body and not the turned head. On the horizon (the default) only
// the camera's yaw counts and heave is world up, since a body leans level
// whatever the mouse aims at: a forward lean while looking down does not dive
// at the floor, and a rolled view (Pinball FX's cabinet mode) does not turn a
// sideways lean into a rise (routine-headtracking src/camera_boundary.cpp:49-70,
// pinball-fx-headtracking src/view_injection.h:122-199). With `horizon` false
// the lean follows the full view. The processor's negative z is a forward
// lean, and its x runs opposite to the frame's right.
Vec3 PositionOffset(const Rot& clean, const HeadPose& p, bool horizon);

// Smoothstep over the window the view takes to ease onto the head pose when
// tracking starts applying again, so it does not jump to wherever the head is.
inline constexpr double kEntryEaseMs = 400.0;
inline float EntryEase(double elapsedMs) {
    if (elapsedMs >= kEntryEaseMs) return 1.0f;
    const float t = static_cast<float>(elapsedMs / kEntryEaseMs);
    return t * t * (3.0f - 2.0f * t);
}

// How long into the ease the view has `share` (0 to 1) of the pose: EntryEase
// run backwards.
inline double EntryEaseMsAt(float share) {
    if (share <= 0.0f) return 0.0;
    if (share >= 1.0f) return kEntryEaseMs;
    return kEntryEaseMs * (0.5 - std::sin(std::asin(1.0 - 2.0 * static_cast<double>(share)) / 3.0));
}

inline HeadPose Scaled(HeadPose p, float k) {
    p.yaw *= k, p.pitch *= k, p.roll *= k, p.x *= k, p.y *= k, p.z *= k;
    return p;
}

}  // namespace uht::pose
