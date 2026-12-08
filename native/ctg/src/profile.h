// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>

#include "profile_shared.h"

// A CTG engine game's profile. The backend finds the camera and the game's
// state itself (discover.h, view.cpp), so a profile names
// nothing by path: it gives the game's defaults.
namespace uht::ctg::profile {

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera. The view keeps the game camera's turn and
// field of view.
struct FirstPerson {
    // [right, up, ahead] from the head bone, along the game camera's level heading and the world's up.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    std::optional<FirstPerson> firstPerson;
    // [reticle]: the game's crosshair is moved onto the shot (reticle.h), through the
    // game's own offset for it (discover.h Reticle).
    std::optional<uht::profile::ReticleShared> reticle;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::ctg::profile
