// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>
#include <vector>

#include "profile_shared.h"

// An HPL1 or HPL2 game's profile. The backend finds the camera, the engine's
// gates, the physics world and the crosshair in the game's code
// (discover.h); a profile adds the game's own state by the name of a script
// function the game registers with no arguments ("GetPlayerHealth"), the
// models the player holds that a [[follow]] turns with the head or [held]
// carried takes with the eye unturned, by the name the game gives each ("Flashlight", "lantern"), the lean's standoff, and what
// the game does not have.
namespace uht::hpl::profile {

struct Path {
    std::string function;
    std::string text;
};

Path ParsePath(const std::string& text);

struct Profile : uht::profile::Shared<Path> {
    uht::profile::CollisionShared collision;
    // [absent] <feature> = "<what the game does not have>", by feature
    // (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
    // [held] carried: the held models, by the name the game gives each, that
    // go with the eye through a lean but never turn with the head, so they
    // slide across the view with the world as it turns.
    std::vector<std::string> carried;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::hpl::profile
