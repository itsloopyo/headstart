// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "profile_shared.h"

// A Kunos game's profile: the camera classes whose compute method the head
// pose goes into. The session gate is the engine's telemetry page, so a
// profile names no gate of its own.
namespace uht::kunos::profile {

struct Profile : uht::profile::Shared<std::string> {
    std::vector<std::string> cameras;  // [view] cameras, plain C++ class names
};

// The profile in `dir` whose [game] exe or also_exe names `exeName`. Throws when
// none does, or on a file that does not parse or names a key it does not know.
Profile Load(const std::wstring& dir, const std::wstring& exeName);
Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::kunos::profile
