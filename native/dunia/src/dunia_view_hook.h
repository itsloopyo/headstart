// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <vector>

#include "config.h"
#include "dunia_discovery.h"
#include "dunia_profile.h"
#include "pose_applier.h"

// The head pose goes into a copy of the source camera the render camera
// builder is handed, so the frame is drawn and culled through the head while
// the game's own camera, which aim, shots and the HUD read, is never written.
// That is how far-cry-6-headtracking draws roll and lean (src/camera_adapter.cpp
// HookedRender) and far-cry-4-headtracking the whole pose (src/camera_hook.cpp,
// on the builder's local camera). Where the engine module takes no inline
// hook (Far Cry 4), the builder is reached by an execute breakpoint instead
// and the copy handed to it in rcx.
namespace uht::duniaview {

// Every builder discovery found: the 64-bit builds' one, or the 32-bit
// builds' (Far Cry 2 has two), each detoured with its own layout. `sights`
// says whether the sights are up, where they are read; empty where not.
void Install(const std::vector<dunia::Discovery>& builders, const cameraunlock::memory::ModuleMap& module, view::Session& session, const Config& config,
             const dunia::profile::Profile& profile, std::function<bool()> sights);

}  // namespace uht::duniaview
