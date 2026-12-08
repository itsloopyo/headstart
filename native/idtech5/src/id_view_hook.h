// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "id_discovery.h"
#include "id_profile.h"
#include "trackers.h"

// The head pose in an id Tech 5 frame. idRenderView::Setup copies the game's
// renderView_t into the render copy and builds the projection, view and MVP
// matrices from it, so writing the game copy's vieworg and viewaxis before
// Setup runs turns everything the frame is drawn and culled with, and putting
// the game's own back after it leaves the game's state untouched: aim, the
// weapon's trace and the HUD's projection all keep the clean view
// (wolfenstein-the-new-order-headtracking src/camera_hook.cpp,
// dishonored-2-headtracking's notes "The engine").
namespace uht::idt::view_hook {

// Binds the profile's paths against the type tables (throwing on any name the
// build does not have), starts the object sweep and hooks Setup.
void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, view::Trackers& trackers, profile::Profile profile);

}  // namespace uht::idt::view_hook
