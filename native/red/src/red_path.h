// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

// What a REDengine profile names in the game, read through its reflection on
// the main thread each frame:
//
//   bb.<Definition>.<Field>           a global blackboard's field, e.g. bb.UI_System.IsInMenu
//   player_bb.<Definition>.<Field>    the player's own blackboard, e.g. player_bb.PlayerStateMachine.SceneTier
//   system.<Class>.<Function>()       a game system's function of no arguments, e.g. system.PhotoModeSystem.IsPhotoModeActive()
//   player.<Function>()               the player's function of no arguments
//
// <Definition> is a property of the game's GetAllBlackboardDefs(). Any of them
// may end in `== <Enum>.<Member>`, which reads true while the value is that
// member. A value reads as a number: a Bool as 0 or 1, an Int32, a Float or an
// enum as itself.
namespace uht::red::path {

struct Path {
    enum class Root { Blackboard, PlayerBlackboard, System, Player };
    Root root = Root::Blackboard;
    std::string a;  // the definition, or the system's class
    std::string b;  // the field, or the function
    std::optional<std::pair<std::string, std::string>> equals;  // enum, member
    std::string text;
};

// Throws std::invalid_argument saying what is wrong.
Path Parse(const std::string& text);

}  // namespace uht::red::path
