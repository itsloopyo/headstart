// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>

#include "profile_shared.h"

// A Naughty Dog engine game's profile. The backend finds the render camera in
// the game's code (discover.h), so a profile names nothing by path: it gives
// the game's defaults and what the game does not have.
namespace uht::nd::profile {

// [first_person]: the eye at the player's head joint, on a key that swoops
// between it and the game's camera. The view keeps the game camera's turn,
// field of view and near plane.
struct FirstPerson {
    // [right, up, ahead] from the head joint along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0, 0};
    // face_view: while the view is from the eye, the move controller is handed the view's level heading as the
    // facing to keep, so the body stays on the view and the game picks the steps for a move across or back from it.
    bool faceView = false;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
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

}  // namespace uht::nd::profile
