// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "red_path.h"
#include "rtti.h"

// A profile path (red_path.h) read through the game's reflection. Main thread
// only.
namespace uht::red::game {

// What one frame's reads share: the player and the blackboard definitions,
// each fetched at most once a frame and released at its end.
class Frame {
public:
    // The local player, or null with `why`.
    void* Player(std::string& why);
    // The player's entity id; false with `why` when there is no player.
    bool EntityId(std::uint64_t& id, std::string& why);
    // The definition handle for `def`, as it lies in GetAllBlackboardDefs(),
    // or null with `why`.
    void* Definition(const std::string& def, std::string& why);

private:
    bool playerTried_ = false, idRead_ = false, defsTried_ = false;
    rtti::Handle player_, defs_;
    std::string playerWhy_;
    std::uint64_t id_ = 0;
};

// Reads `p` as a number (an `== <Enum>.<Member>` path as 1 or 0); false with
// `why` when it cannot be read this frame. Throws when the game lacks a
// function every build has.
bool Read(Frame& f, const path::Path& p, double& out, std::string& why);

}  // namespace uht::red::game
