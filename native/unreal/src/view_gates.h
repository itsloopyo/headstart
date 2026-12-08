// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include "ue_path.h"
#include "view_scene.h"

// What holds the head pose off a frame: the engine's own gates (the mouse
// cursor, a view target that is not the pawn, a paused game) and the
// profile's [[gate]] sections.
namespace uht::view {

namespace cu = ::cameraunlock::unreal;

class Gates {
public:
    // `gameplayStatics` is GameplayStatics' class default. Throws when the
    // build has no IsGamePaused.
    Gates(Scene& scene, const ue::Discovery& discovery, const cu::Reflection& refl, std::uintptr_t gameplayStatics);

    // The profile whose gates are asked from here on; it must outlive this.
    // Throws when one of its gates needs a function the build lacks.
    void Use(const profile::Profile& profile);

    // Game thread. Why the pose is held off this frame for `controller`'s
    // view, which the game made at `location` and `rotation`; empty when it applies.
    std::string HeldBy(std::uintptr_t controller, const cu::FVector& location, const cu::FRotator& rotation);

    // Game thread. The first of `reasons` whose [[gate]] holds for
    // `controller`'s view by a value it read, empty when none does.
    std::string HeldFor(const std::vector<std::string>& reasons, std::uintptr_t controller, const cu::FVector& location,
                        const cu::FRotator& rotation);

private:
    bool GamePaused(std::uintptr_t controller) const;
    bool ViewNear(std::uintptr_t component, const profile::Gate& gate, const cu::FVector& location,
                  const cu::FRotator& rotation, std::string& why) const;
    std::string GateHolds(const profile::Gate& gate, const Roots& roots, const cu::FVector& location,
                          const cu::FRotator& rotation);
    std::string ViewTargetHeld(std::uintptr_t viewTarget, std::uintptr_t pawn) const;

    Scene& scene_;
    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    const profile::Profile* profile_ = nullptr;
    cu::ScriptFunction isGamePaused_;
    std::uintptr_t gameplayStatics_;
    cu::ScriptFunction componentLocation_;
    cu::ScriptFunction componentForward_;
};

}  // namespace uht::view
