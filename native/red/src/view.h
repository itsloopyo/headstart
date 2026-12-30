// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "stereo_sites.h"

// The head pose on the frame's camera. The camera publish's params builder
// builds the camera everything is drawn through from the camera's own pose;
// the head pose is put on that pose for the publish's call to the builder alone
// and the clean one put back after, so the camera's transform getter, which the
// crosshair raycast and the targeting ask, and the builder's other callers get
// the clean view.
//
// The pose is computed on the frame tick (Tick), from the last publish's clean
// view, and the publish that follows puts that same pose on its own clean
// view. The crosshair is placed in the same tick, after it, for the head pose
// the frame is drawn with: computed in the publish, it was a frame older than the
// view it sat in, and trailed the world while the head moved.
namespace uht::red::view {

// Hooks the params builder. Throws when the hook cannot go in.
void Install(std::uintptr_t base, const discover::Found& found, uht::view::PoseApplier& applier,
             const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Has the game choose the plants it draws from where the head faces, and not from where the aim does. After Install.
void InstallFoliage(std::uintptr_t base, const stereo_sites::Foliage& foliage);

// The last published camera's clean and drawn orientation (REDengine
// quaternions) and eye (metres), for what checks the aim against them. Clean
// before the first, or when the last frame drew no pose; Busy when every try
// met the publish writing it, so the caller skips this frame. Any thread.
struct Last {
    float clean[4], drawn[4];
    double cleanEye[3], drawnEye[3];
};
enum class Snapshot { Posed, Clean, Busy };
Snapshot LastView(Last& out);

// The frame tick's share: computes this frame's pose. Main thread, every
// tick, whatever else the tick could not do (a held pose eases out here).
void Tick();
// The view Tick computed: the last publish's clean view and the drawn one this
// frame's publish will make from it. Clean before the first publish or while
// no pose applies. A publish more than a second after the last tick
// draws no pose. Main thread.
Snapshot TickView(Last& out);

}  // namespace uht::red::view
