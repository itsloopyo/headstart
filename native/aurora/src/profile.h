// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// The Witcher profile. The backend finds the camera, the client's state (its
// gates), the camera's picks, the scene's hit check and the player's model in
// the game's code (discover.h), so a profile names nothing by path: it gives
// the game's defaults, the lean's standoff and the first-person eye.
namespace uht::aurora::profile {

// [first_person]: the eye between the player model's eyes, on a key that
// swoops between it and the game's camera.
struct FirstPerson {
    // [right, up, ahead] from between the eyes along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // The FOV from the eye, measured high; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    // Parts of the player's model scaled to nothing while the view is at the
    // eye, the parts under each with it. While hidden the eye is held at the
    // eyes' offset from the first, so it is the part they are under.
    std::vector<std::string> hideParts;
    // The player's body model drawn facing where the eye looks, while the
    // game keeps its own heading for the creature.
    bool faceView = false;
    // The game's camera mode first person plays in, the one whose mouse turns
    // the camera and whose movement keys strafe; the player's own mode is put
    // back when first person ends. Unset, the mode is left alone.
    std::optional<int> cameraMode;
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

}  // namespace uht::aurora::profile
