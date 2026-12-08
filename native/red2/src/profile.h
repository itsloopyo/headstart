// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>

#include "profile_shared.h"

// The Witcher 2 profile. The backend finds the camera, the gates, the
// player and the trace in the game's code (discover.h), so a profile names
// nothing by path: it gives the game's defaults, the lean's standoff and the
// first-person eye.
namespace uht::red2::profile {

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera.
struct FirstPerson {
    // [right, up, ahead] from the head bone along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0.05, 0.1};
    // The FOV from the eye, measured high; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    // Played like a shooter from the eye: the body held facing the view.
    bool shooterControls = false;
    // The categories of the player's mounted items whose entities are hidden
    // from the eye; they still cast their shadows.
    std::vector<std::string> hideItems;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    std::optional<FirstPerson> firstPerson;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::red2::profile
