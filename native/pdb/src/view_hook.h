// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "config.h"
#include "profile.h"
#include "symbols.h"
#include "trackers.h"

namespace uht::pdb::view {

// Binds the profile's names against `symbols` and detours the view hook and
// every [[scope]]. Throws, naming the path or function, when anything does not
// bind; nothing is hooked then. Waits for a function-pointer hook to be set.
void Install(const Symbols& symbols, const profile::Profile& profile, uht::view::Trackers& trackers, const Config& config);

// Binds the profile's names as Install would, hooking and waiting for nothing,
// and says what each name bound to. Throws as Install does.
std::vector<std::string> Check(const Symbols& symbols, const profile::Profile& profile);

}  // namespace uht::pdb::view
