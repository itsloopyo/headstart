// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// Black & White's profile. The backend finds what it uses in the game's code,
// so a profile names nothing in the game by path: it gives the game's
// defaults, the lean's collision, what becomes of the sea and the screen's size.
namespace uht::lionhead::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    // [sea] hide: the game draws without its sea while the head pose is on.
    bool seaOff = true;
    // [screen] desktop_size: a fullscreen game is switched to the desktop's resolution.
    bool desktopSize = true;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::lionhead::profile
