// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>

#include "profile_shared.h"

// Just Cause's profile. The backend finds the camera, the camera manager and
// the player itself (discover.h), so a profile names nothing by path: it gives
// the game's defaults and the first-person eye.
namespace uht::avalanche1::profile {

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera.
struct FirstPerson {
    // [right, up, ahead] from the head bone along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0.05, 0.1};
    // The FOV from the eye, measured high; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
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

}  // namespace uht::avalanche1::profile
