// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include <cameraunlock/unreal/ue_reflection.h>
#include <cameraunlock/unreal/ue_screen.h>

// The crosshair of a game that asks its controller where the crosshair goes on
// screen ([reticle] screen_position): Gearbox's AOakPlayerController hands back
// CrosshairScreenPosition (or its override), a fraction of the view across and
// down, and both its HUD and its aim ask. The aim bends the shot through that
// point of the view it aims by, which is the clean one, so it must keep the
// game's answer; the HUD draws the crosshair there, which with the head turned
// is no longer where the shot goes. So the HUD's asks, known by the code of the
// [reticle] asked_by class on the stack, get where the line through that point
// of the clean view lands in the drawn view, and every other ask is the game's.
namespace uht::reticle {

namespace cu = ::cameraunlock::unreal;

// A view's lens: how far off the middle of the viewport a direction lands per
// unit of its tangent, across and up, in half viewports.
struct Lens {
    double kx = 0, ky = 0;
};

// The lens of a view drawn on a viewport `w` by `h` pixels, read off where a
// point `tangent` off the view's axis, to the right and up alike, landed:
// (px, py), in pixels from the top left.
inline Lens LensOf(double px, double py, double w, double h, double tangent) {
    return {(px - w / 2) / (w / 2) / tangent, (h / 2 - py) / (h / 2) / tangent};
}

// The way the shot goes, a unit vector: through the point `stock` of a view
// turned by `clean` and seen through `lens`. `stock` is the game's own
// crosshair position, a fraction of the view across and down.
inline cameraunlock::unreal::FVector ShotDirection(const cameraunlock::unreal::FQuat4d& clean, const std::array<double, 2>& stock,
                                                   const Lens& lens) {
    const cameraunlock::unreal::FVector dir =
        cameraunlock::unreal::QuatRotateVec(clean, {1.0, (2 * stock[0] - 1) / lens.kx, (1 - 2 * stock[1]) / lens.ky});
    const double len = std::sqrt(dir.X * dir.X + dir.Y * dir.Y + dir.Z * dir.Z);
    return {dir.X / len, dir.Y / len, dir.Z / len};
}

class ScreenPosition {
public:
    using Trace = std::function<std::optional<cameraunlock::unreal::FVector>(const cameraunlock::unreal::FVector&,
                                                                             const cameraunlock::unreal::FVector&)>;

    // Off the game thread, at install: finds the getter and detours it. Throws
    // with what was not found.
    ScreenPosition(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                   const profile::Reticle& reticle);

    // Game thread, once a frame after the view is decided: where the HUD's
    // crosshair goes for `controller`, from the clean view the game aims by and
    // the view being drawn.
    void Update(std::uintptr_t controller, const cameraunlock::unreal::FVector& cleanLocation,
                const cameraunlock::unreal::FRotator& cleanRotation, const cameraunlock::unreal::FVector& location,
                const cameraunlock::unreal::FRotator& rotation, const Trace& trace);
    // Game thread: the HUD gets the game's own answer until the next Update.
    void Clear();

private:
    // Logs `why`, with `detail` after it, when `why` is not the reason last
    // logged; "" for the crosshair following the aim.
    void Report(const char* why, const char* detail = "");

    profile::Reticle reticle_;
    cu::Screen screen_;
    std::string reported_ = "unset";
};

}  // namespace uht::reticle
