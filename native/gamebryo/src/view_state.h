// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <memory>

#include <cameraunlock/ads/deferred_rig_lean.h>
#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/math/vec3.h>

#include "gamebryo_profile.h"
#include "pose_applier.h"
#include "view_math.h"

// What the view's hooks share within a frame: the pose on the world camera
// (made at the frame's first cull, taken off at Present), the lean split, the
// weapon view and where the clean aim lands. Each hook's own bookkeeping
// lives in its file (view_pick, view_passes, view_crosshair, view_cull_fit).
namespace uht::gamebryo::view {

using V3 = cameraunlock::math::Vec3;

// How often the per-frame checks put a line in the log.
constexpr ULONGLONG kReportEveryMs = 5000;

// Where the clean aim lands, in the posed camera's axes (forward, up, right),
// and the lens it is drawn through.
struct AimPoint {
    bool valid = false;
    float inCamera[3] = {1, 0, 0};
    float tanX = 0, tanY = 0;
};

struct State {
    profile::Profile profile;
    std::unique_ptr<uht::view::PoseApplier> applier;

    // The world camera as the game placed it and as written, this frame.
    float* matrix = nullptr;
    float before[9]{}, after[9]{};
    bool hasRotation = false;
    float* position = nullptr;
    float positionBefore[3]{}, positionAfter[3]{};
    bool hasPosition = false;
    float nearUnits = 0;
    // The thread the pose was made on, the render thread.
    DWORD poseThread = 0;
    // The world camera's own frustum at the last pose made.
    float posedLens[3]{};
    // A cull this frame left clean at the first-person lens, and that lens.
    bool skippedLens = false;
    float skipped[3]{};

    // The lean split between the world camera and the first-person skeleton root.
    cameraunlock::ads::DeferredRigLean rig;
    WeaponView weapon;
    struct OffWalls {
        cameraunlock::camera::LeanClamp clamp;
        double atMs = 0;
    } standingLean, standingRise;
    AimPoint aim;
    bool tileHidden = false;
    // The pose is the clean camera's own, held so that an eye can be put aside from it.
    bool untracked = false;
    // The left, right, top and bottom half tangents of the headset's lens an eye is being drawn for.
    const float* edges = nullptr;
    // The last frame the game showed its crosshair in had the reticle drawn in
    // its place; while false the tile is left to the game.
    bool reticleDrawn = true;
    // The free look aim marker's opacity this frame, 0 outside that mode.
    float markerOpacity = 0;

    bool loggedFirst = false;
    bool loggedOtherFrustum = false;
    bool loggedFirstPersonCull = false;
    bool loggedOtherLensCull = false;
    bool loggedOtherLensUnknown = false;
    bool loggedExactOtherFrustum = false;
    ULONGLONG fovLoggedAt = 0;
};

extern State* g;

// NiCamera's cached projection, rebuilt from its transform and frustum.
void UpdateProjection(std::uint8_t* camera);

// Whether the world camera still holds this frame's pose: the rotation
// (StillPosed) and the eye (PositionStillPosed) the pose wrote, unchanged.
// `restoring` checks even after a live check failed.
bool StillPosed(float* matrix, bool restoring = false);
bool PositionStillPosed(float* position, bool restoring = false);

}  // namespace uht::gamebryo::view
