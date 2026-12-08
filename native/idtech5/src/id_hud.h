// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "id_discovery.h"
#include "id_frame.h"
#include "id_path.h"
#include "live_objects.h"
#include "pose_applier.h"

// The HUD under a tracked view. The frame is drawn from the tracked eye while
// the game aims from its own, so the crosshair at the middle of the screen no
// longer marks the shot: it is drawn where the clean aim's hit lands in the
// tracked view, and the sprites drawn around it move with it. In free look
// with a marker the crosshair the game hides with the sights up is drawn
// there too, at the marker's opacity. A Scaleform
// crosshair (Void) is drawn by the game's own world-point placement, which
// projects through idView's matrix of the game's own view, so it is handed the
// point that sits in that view where the hit sits in the tracked one. World
// markers go one of two ways. In Wolfenstein idView's cached matrix is rebuilt
// from the tracked eye (wolfenstein-the-new-order-headtracking
// src/reticle_hook.cpp). Void sets that matrix from the game's view outside the
// rebuild, so there the marker functions' own projections are given the
// tracked view (dishonored-2-headtracking src/hooks/marker_hook.cpp).
namespace uht::idt::hud {

// Where a path's root object is now, 0 while there is none.
using RootFn = std::uintptr_t (*)(const Path&);

struct ReticleSetup {
    BoundPath sprite;               // ends at the crosshair's idSWFSpriteInstance
    std::vector<BoundPath> follow;  // more idSWFSpriteInstances moved with it
    BoundPath view;                 // ends at the renderView_t the game aims from
    std::uint32_t mask = 0;
    double distanceCm = 0;
};

struct ElementSetup {
    ElementReticle element;
    std::uint32_t mask = 0;
    double distanceCm = 0;
};

// The clean view the frame's pose was computed from, which the element
// reticle aims from. Frame thread, every frame Setup poses.
void NoteCleanView(const Vec3& origin, const Mat3& axis);

// Hooks the HUD element's update. Throws when the hook cannot be made.
void InstallElementReticle(const Discovery& d, LiveObject& game, view::PoseApplier& applier, double cmPerUnit, ElementSetup setup);

// Hooks the SWF sprite draw. Throws when the hook cannot be made.
void InstallReticle(const Discovery& d, LiveObject& game, view::PoseApplier& applier, double cmPerUnit, ReticleSetup setup,
                    RootFn root);

// Hooks idView's matrix rebuild. Throws when the hook cannot be made.
void InstallMarkers(const Discovery& d, view::PoseApplier& applier, double cmPerUnit);

// Hooks the marker projection d.markers found. Throws when a hook cannot be made.
void InstallMarkerProjection(const Discovery& d, view::PoseApplier& applier, double cmPerUnit);

}  // namespace uht::idt::hud
