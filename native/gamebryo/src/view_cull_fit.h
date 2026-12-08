// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The world is not drawn through RenderAccumulator with the world camera (a
// rig probe counted none in New Vegas, about 16 posed culls a frame), so the
// planes are checked at Present while the pose is still on: the last planes
// culled at the posed lens against the camera's view at that lens (New
// Vegas's first-person pass leaves the camera at its own lens). The planes
// were built from that same view, so the fit shows whether their layout is
// read right and whether the view moved after the cull, not that nothing is
// drawn through a view other than the culled one. The worst fit is logged
// every 5 s that had a posed frame, for the first 12 fits and the first 4
// reports with nothing to compare.
namespace uht::gamebryo::view::cull_fit {

// A posed cull at the posed lens built `planes` (the culling process's plane
// set) through `lens` (the camera's frustum, left, right, top and bottom).
void Culled(const void* planes, const float lens[4]);

// The frame's culls so far are no longer the posed view's.
void Forget();

// At Present, before the pose comes off.
void AtPresent();

}  // namespace uht::gamebryo::view::cull_fit
