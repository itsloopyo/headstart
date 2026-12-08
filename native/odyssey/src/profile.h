// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>

#include "profile_shared.h"

// The KotOR profile. The backend finds the camera, the client's input class
// (its gates), the free look node and the scene's segment query in the
// game's code (discover.h), so a profile names nothing by path: it gives the
// game's defaults, the lean's standoff and the first-person eye.
namespace uht::odyssey::profile {

// [first_person]: the eye at the player model's free look node, on a key that
// swoops between it and the game's camera.
struct FirstPerson {
    // [right, up, ahead] from the free look node along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // The FOV from the eye, measured high; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
    // shooter_controls: from the eye, the camera's turn keys move sideways and
    // the mouse turns the camera, as a modern shooter's controls go.
    bool shooterControls = false;
};

// [head]: the player's head turns toward where the view looks, through the
// game's own look-at, as far as the neck reaches.
struct Head {
    double arcAcrossDeg = 0, arcUpDownDeg = 0;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    std::optional<FirstPerson> firstPerson;
    std::optional<Head> head;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::odyssey::profile
