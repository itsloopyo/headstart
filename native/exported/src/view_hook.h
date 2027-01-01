// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "config.h"
#include "frame.h"
#include "game.h"
#include "path.h"
#include "trackers.h"
#include "view_types.h"

namespace uht::vr { struct View; }

namespace uht::exported::view {

using BeginHeadset = const vr::View* (*)(bool playing);
void UseHeadset(BeginHeadset begin);

// Hooks the profile's view function: the head pose goes onto the camera for
// the call and comes off after it, and every [[copy]] goes back to the clean
// view, so the aim stays where the mouse put it. Hooks every [[follow]] too.
void Install(const Bound& bound, const profile::Profile& profile, uht::view::Trackers& trackers, const Config& config);

// The last view the hook drew, clean and tracked, in the shared frame; nothing
// before the first or while the pose is held off. Any thread.
struct Drawn {
    Vec3 cleanLocation, location;
    Rot cleanRotation, rotation;
    double fov = 0;  // degrees, as [view] fov reads; 0 when it has none
    bool verticalFov = false;  // [view] fov_axis
    // How far down the clean aim [collision]'s call met the world, in cm, for
    // a crosshair that is not a GUI element and has no [reticle] distance of
    // the game's own: infinity when the cast ran and met nothing, nothing
    // when there is no cast or it could not run.
    std::optional<double> aimCm;
};
std::optional<Drawn> LastDrawn();

// A clean, untracked camera can still draw both eyes.
bool Playing();

// What a bound path is evaluated with, inside a hook handed `args`.
Runtime RuntimeFor(const std::uint64_t* args, std::size_t count);

}  // namespace uht::exported::view
