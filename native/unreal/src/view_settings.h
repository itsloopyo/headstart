// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_reflection.h>

#include "body_copy_flag.h"

// What a view of the game is exposed, coloured and lit by: a PostProcessSettings, with each value's bOverride_ beside it.
//
// The engine makes a view's out of its console, the level's volumes and the camera's own, and whatever the game's code changes
// in between. A SceneCapture2D gets the first two alone, so a game that sets the exposure on its camera is darker or brighter
// in the scope than round it. ViewSettings hands a capture what the player's own view came out with in the end.
namespace uht::eyes {

namespace cu = ::cameraunlock::unreal;

struct PlayersLook {
    std::span<const std::uint8_t> drawn;  // the settings the player's last view was drawn with, empty before one is known
    std::uintptr_t camera = 0;            // the settings of the game's camera in this frame
    float weight = 0;                     // and how much of them the engine takes
};

class ViewSettings {
public:
    // `settings` is the PostProcessSettings struct. Throws when it is not as the engine has it.
    ViewSettings(const cu::Reflection& refl, std::uintptr_t settings);

    // Makes the PostProcessSettings at `into` override everything with what `look` has. What is an object of the game's is
    // taken from the camera, where it is alive, and not from a view that is over. `look.drawn` is not empty.
    void Give(const PlayersLook& look, std::uintptr_t into) const;

    // The camera's list of post process materials lies in the settings at `into` for as long as this does. The list is the
    // camera's, and two that own it would both free it.
    class LentMaterials {
    public:
        LentMaterials(const ViewSettings& settings, const PlayersLook& look, std::uintptr_t into);
        ~LentMaterials();
        LentMaterials(const LentMaterials&) = delete;
        LentMaterials& operator=(const LentMaterials&) = delete;

    private:
        std::uint8_t* at_ = nullptr;
    };

    // Those `drawn` has otherwise than the settings at `other`, for the log.
    std::string Differences(std::span<const std::uint8_t> drawn, std::uintptr_t other) const;

private:
    struct Value {
        std::string name;
        std::int32_t at = 0, size = 0;
        std::uint8_t mask = 0;  // a bool's bit, or 0 for one that is all of its bytes
        bool real = false;
        first_person::Flag over;
    };
    std::vector<Value> values_;
    // The colour table and how much of it there is, and the materials.
    std::int32_t table_ = -1, tableShare_ = -1, materials_ = -1;
    first_person::Flag tableOver_, tableShareOver_;
};

}  // namespace uht::eyes
