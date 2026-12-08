// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// The Titanium profile. The backend finds the render camera, its hand-over,
// the game states and the camera manager the gates read in the engine's own
// code (discover.h), so a profile names nothing by path: it gives the game's
// defaults and the first-person eye.
namespace uht::titanium::profile {

// [first_person]: the eye at the player's head joint, on a key that swoops
// between it and the game's camera. The game's FOV is kept.
struct FirstPerson {
    // The joint the eye is put at, by its name in the player's skeleton.
    std::string joint;
    // [right, up, ahead] from the joint along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // The near plane while the view is moved; 0 keeps the game's.
    double nearClipM = 0;
    // Joints of the player's skeleton hidden, with every joint below them,
    // while the view is at the eyes.
    std::vector<std::string> hide;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    std::optional<FirstPerson> firstPerson;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::titanium::profile
