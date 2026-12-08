// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>
#include <cameraunlock/unreal/ue_screen.h>

// The mark free look with a marker puts on the aim while the sights are up. The
// head moves the view off the gun, so the weapon's own sights stop saying where
// the round lands. The point is placed by the engine's own projection through
// the view being drawn, as the crosshair mover places the game's crosshair, and
// drawn by the shared marker (aim_marker_overlay.h) on the renderer read off the
// swap chain the game presents.
namespace uht::aim {

namespace cu = ::cameraunlock::unreal;

class Marker {
public:
    // Throws when the engine functions the point is projected with are not loaded.
    Marker(const ue::Discovery& discovery, const cu::Reflection& refl);

    // Game thread, once a frame after the view is decided: the mark on `aim`,
    // as opaque as `opacity` (PoseApplier::MarkerOpacity), where it lands in
    // the view being drawn.
    void Show(std::uintptr_t controller, const cameraunlock::unreal::FVector& aim, float opacity);
    // Game thread: no mark this frame.
    void Hide();

private:
    cu::Screen screen_;
    bool shown_ = false;
};

}  // namespace uht::aim
