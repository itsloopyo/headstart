// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "config.h"
#include "discover.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the frame's render camera only. The job that prepares the
// render frame copies screen 0's render camera into the frame (discover.h);
// its call to the copy is pointed at the backend, which lets the copy run,
// writes the head-posed axes and eye into the frame's camera and has the
// engine's own matrix update rebuild its matrices from them. The render,
// the cull among it, draws from that camera; the global render camera the
// game reads (the aim, the AI) is never touched.
namespace uht::nd::view {

// `module` is the exe's load address. Throws when the call cannot be redirected.
void Install(std::uintptr_t module, const found::Found& f, uht::view::Trackers& trackers, const Config& config,
             const profile::Profile& profile);

// Switches between first person and the game's camera; the profile's FirstPersonKey calls it.
void ToggleFirstPerson();

}  // namespace uht::nd::view
