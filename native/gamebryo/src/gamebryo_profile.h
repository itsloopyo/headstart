// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "gamebryo_discovery.h"
#include "profile_shared.h"

// A Gamebryo game's profile: the shared sections ([game] engine = "gamebryo"),
// with paths naming what discovery found:
//   menu_mode       the interface is in any mode but gameplay (a menu is up)
//   console         the console is open
//   menu.<Class>    the menu of that RTTI class is shown (menu.InventoryMenu)
//   third_person    the player's camera is in third person
//   in_combat       the player is in combat
//   aiming          the player has the sights up
//   in_world        the player stands in a loaded cell
//   setting.<Name>  a float game setting by its full name, for [zoom] base
// Gates are while_true or while_false on those, and [collision] takes enabled.
namespace uht::gamebryo::profile {

struct Path {
    enum class Kind { MenuMode, Console, Menu, ThirdPerson, InCombat, Aiming, InWorld, Setting };
    Kind kind = Kind::MenuMode;
    std::string name;  // Menu: the class; Setting: the setting's name
};

// [head]: the bone of the player's third-person skeleton that turns with the
// tracked head, by name.
struct Head {
    std::string bone;
};

// [frame_rate]: what the frame-rate unlock (FrameRateUnlock) finds the game's
// frame timer and physics step by, and the frame-rate mods that already do
// its job (frame_rate_scan.h).
struct FrameRate {
    std::string timerClamp;   // the setting whose reader sets the timer's clamp ("iFPSClamp:General")
    std::string physicsStep;  // the Havok step setting ("fMaxTime:HAVOK")
    std::vector<std::string> mods;  // paths relative to the game's folder
};

// [stereo]: the game in 3D.
struct Stereo {
    double screenM = 3;  // how far off what sits on the screen itself is
    std::string off;     // why this game is drawn neither in 3D nor for a headset; empty where it is
};

// [vr]: the player inside the game with a VR headset on.
struct Vr {
    // The menus in which the player stays inside the game, though a gate holds the head pose off in them.
    std::vector<Path> staysIn;
};

struct Profile : uht::profile::Shared<Path> {
    // The lean is kept out of walls with a ray on the player's own collision filter.
    bool collision = true;
    std::optional<Head> head;
    std::optional<FrameRate> frameRate;
    Stereo stereo;
    Vr vr;
};

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or
// also_exe names `exeName`. Throws when there is none: every value the
// backend needs from a game (its menus, its FOV setting) comes from it.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

Profile Parse(const std::string& text, const std::string& source);

// What discovery has to find for this profile: its FOV setting and its menus.
Request DiscoveryRequest(const Profile& profile);

}  // namespace uht::gamebryo::profile
