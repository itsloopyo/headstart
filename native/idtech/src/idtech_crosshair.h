// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "idtech_discovery.h"
#include "idtech_profile.h"
#include <cameraunlock/memory/memory_view.h>

// The crosshair on the clean aim: which of the movers in idtech_world.h the
// profile's [reticle] and the game's build call for, found and hooked, with
// the [markers] of the logic UI.
namespace uht::idtech::crosshair {

struct Context {
    const Discovery& d;
    const cameraunlock::memory::ModuleMap& map;
    const cameraunlock::memory::CodeMap& code;
    const profile::Profile& p;
    double cmPerUnit;
    // The pose goes only on the renderer's own copy of the view, with the
    // models drawn at the world's FOV; `viewOrigin` is then renderView_t.vieworg.
    bool poseOnRendererCopy;
    std::int32_t viewOrigin;
};

// Says in the log and the feature log what moves the crosshair, or why
// nothing does. True when what was hooked draws from the frame's view, which
// world::NoteView must then be given. Throws on a [reticle] or [markers] key
// this build of the engine has no mover for.
bool Install(const Context& c);

}  // namespace uht::idtech::crosshair
