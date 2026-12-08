// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "profile_shared.h"

// An Asobo engine game's profile. The backend finds the camera, the game's
// flow and the player's state itself (discover.h, flow.h, player.h), so a
// profile names nothing by path: it gives the game's defaults.
namespace uht::asobo::profile {

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera.
struct FirstPerson {
    // The head bone's 64-bit name key, as the game keeps it in the bone
    // (discover.h Skeleton boneKey): the game names bones by key alone.
    std::uint64_t headBone = 0;
    // [right, up, ahead] from the head bone along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0.06, 0.1};
    // The near plane drawn from the eye, in metres.
    double nearClipM = 0.1;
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

}  // namespace uht::asobo::profile
