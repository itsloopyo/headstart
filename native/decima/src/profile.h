// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// A Decima engine game's profile. The backend finds the camera, the player
// and the player's state itself (discover.h, view.cpp), so a profile names
// nothing by path: it gives the game's defaults.
namespace uht::decima::profile {

using Profile = uht::profile::Shared<uht::profile::NoPath>;

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::decima::profile
