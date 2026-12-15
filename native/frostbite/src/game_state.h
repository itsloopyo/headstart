// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>

#include "discover.h"

// Whether the player is playing, asked of the game each frame: whether his character is alive, and whether the game has
// taken the camera from him, as it does in a cutscene. Both go through the game's own checks (discover.h Alive, Inputs).
namespace uht::frostbite::game_state {

enum class Playing { Yes, NoCharacter, Dead, Cutscene };

// Why the head pose is held off, "" when it is not. `cutscenes` is CutsceneTracking, which lifts a cutscene and nothing
// else.
inline const char* Holds(Playing playing, bool cutscenes) {
    switch (playing) {
        case Playing::Yes: return "";
        case Playing::NoCharacter: return "there is no player character";
        case Playing::Dead: return "the player is dead";
        case Playing::Cutscene: return cutscenes ? "" : "a cutscene has the camera";
    }
    throw std::logic_error("the game's state is one the backend does not know");
}

// After player::Install. Either part may be missing, and is then never the answer.
// `size` is how much of memory the exe takes from `module`.
void Install(std::uintptr_t module, std::size_t size, const std::optional<found::Alive>& alive, const std::optional<found::Inputs>& inputs);

// Called from the view setup, under the view's lock only.
Playing Now();

}  // namespace uht::frostbite::game_state
