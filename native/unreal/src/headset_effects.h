// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "headset_math.h"
#include "view_settings.h"

// What the engine draws over a view that does not go with eyes inside the scene: all that is centred on the
// picture (a vignette, colour fringes, flares, dirt on a lens), grain, and what is blurred by a camera's focus or
// its movement.
//
// The engine works the strength of each out anew for every view, out of its volumes, the camera's settings and
// its console, and keeps the result in the FSceneView it hands to its renderer. That is where they are set to
// nothing, for each eye's view alone, so there is nothing to give back. Where in a view the result lies is not
// reflected: it is found once, by values put into the camera's own settings, which come last of all.
namespace uht::headset {

class Effects {
public:
    // Both must outlive this.
    Effects(const cu::Reflection& refl, const cameraunlock::memory::Memory& mem);

    // Game thread, in a view call for an eye: `location` is the Location of the MinimalViewInfo that is handed back.
    void Plant(std::uintptr_t location);
    // After it: the FSceneView the engine made of that, or 0. Whether values of ours were planted in it, and then it is
    // not to be seen.
    bool Quiet(std::uintptr_t view);

    // What the last view was drawn with, without what is taken out of it, and the settings of the camera whose
    // MinimalViewInfo.Location is `location`.
    eyes::PlayersLook Look(std::uintptr_t location) const;

private:
    struct Bit {
        std::int32_t byte = 0;
        std::uint8_t mask = 0;
    };
    void GiveUp(const std::string& why);

    const cameraunlock::memory::Memory& mem_;
    // From MinimalViewInfo.Location.
    std::ptrdiff_t settings_ = 0, weight_ = 0;
    // From the settings' own start.
    std::vector<Bit> overrides_;         // every bOverride_ of them
    std::vector<Planted> planted_;
    std::vector<Bit> plantedOverrides_;
    std::vector<std::size_t> off_;
    std::string names_;
    std::size_t size_ = 0;
    std::optional<std::size_t> at_;  // where in an FSceneView they start
    std::vector<std::uint8_t> drawn_;
    bool gaveUp_ = false;
    bool holds_ = false;  // the view about to be made has the planted values
    int tries_ = 0;
};

}  // namespace uht::headset
