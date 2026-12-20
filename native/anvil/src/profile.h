// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// An AnvilNext game's profile. The backend finds the camera, the menu test,
// the frustum builder and the ray cast in the game's code (discover.h), so a
// profile names nothing by path: it gives the game's defaults.
namespace uht::anvil::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    // [collision]: how far a lean keeps the eye from what a shot stops at (lean.h).
    uht::profile::CollisionShared collision;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::anvil::profile
