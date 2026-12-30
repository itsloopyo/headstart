// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <string>

#include <cameraunlock/re_engine/scene.h>

#include "rt/rt.h"

namespace uht::re::ray_tracing {

// What the game is told when it asks whether its ray tracing is on. The denoiser keeps one history for the camera, so with
// two eyes each frame throws away the other's and the light that bounces off walls is lost in both. The player's option is
// never written: what it says by then holds again once both eyes are gone.
class Held {
public:
    // Whether that is a change.
    bool Hold(bool on) { return held_.exchange(on, std::memory_order_relaxed) != on; }
    bool Answer(bool game) const { return game && !held_.load(std::memory_order_relaxed); }

private:
    std::atomic<bool> held_{false};
};

// Runs `run` with `on` reading `now`, and puts back what it was.
template <class Run>
void During(bool& on, bool now, Run&& run) {
    const bool was = on;
    on = now;
    run();
    on = was;
}

// `setting` is the "Type.member" of a component of the game's that says whether ray tracing is on: a method that takes
// nothing, or a field, which reads off only while `update` runs. `update` is the method of the same type that looks at it and
// switches the renderer: Resident Evil 2 and 7 run it every frame, Resident Evil 3 only when the option changes. Throws
// naming what the game does not have.
void Install(const std::string& setting, const std::string& update);

// Game thread. On from the first frame that is to have two eyes until 3D and VR are off or refused, flat menus between
// included. A change has the game look again.
void Hold(bool on, rt::Scene& scene, void* ctx);

}  // namespace uht::re::ray_tracing
