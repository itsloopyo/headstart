// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"
#include "remaster.h"

// ObsCure's profile. The backend finds what it uses in the game's code, so a
// profile names nothing in the game by path: it gives the game's defaults,
// the lean's collision and the [remaster] parts.
namespace uht::obscure::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    remaster::Settings remaster;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::obscure::profile
