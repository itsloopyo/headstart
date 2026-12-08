// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// A Stormworks profile. The backend reaches the camera through the game's
// shader uniforms and finds the frustum builder in the game's code
// (discover.h), so a profile names nothing by path: it gives the game's
// defaults and what the game does not have.
namespace uht::stormworks::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::stormworks::profile
