// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "profile_shared.h"

// A 4A Engine game's profile. The engine layer finds the camera block, the view
// builder and the matrix narrowing routine, and the game's own values (the
// equipment, the pause, the torch, the sights), from the code that uses them
// (discovery.h). The profile says which of those values gate, follow and aim:
// a gate, a follow or an aiming path names one of values::kDiscovered, and a
// value discovery does not find on a build leaves what reads it off, which the
// log says.
namespace uht::four_a::profile {

using Gate = uht::profile::BasicGate<std::string>;
using Profile = uht::profile::Shared<std::string>;

// The value names a profile reads: gates, follows and aiming paths.
std::vector<std::string> ValuesRead(const Profile& p);

// The profile in `dir` for `exeName`, else the engine defaults (the camera
// alone). Throws on a file that does not parse or names a key it does not know.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::four_a::profile
