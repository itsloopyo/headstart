// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>

#include "profile_shared.h"

// A Frostbite game's profile. The backend finds the view setup in
// the game's code (discover.h), so a profile names nothing by path: it gives
// the game's defaults and what the game does not have.
namespace uht::frostbite::profile {

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera. The view keeps the game camera's turn and
// field of view.
struct FirstPerson {
    // [right, up, ahead] from the head bone, along the bone's own axes, so the eye stays at the face as the head bends.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    // [collision]: how far a lean keeps the eye from walls (lean.h).
    uht::profile::CollisionShared collision;
    std::optional<FirstPerson> firstPerson;
    // [absent] <feature> = "<what the game does not have>", by feature
    // (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::frostbite::profile
