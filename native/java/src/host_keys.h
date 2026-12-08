// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <utility>
#include <vector>

#include "profile.h"

namespace uht::java::host_keys {

// Name, value pairs laid end to end, as Host.start takes them.
std::vector<std::string> Flatten(const std::vector<std::pair<std::string, std::string>>& pairs);

// What Host.start hands the module: the profile's [[module]] keys, then the [reticle] and
// [head] values the module reads, flattened.
std::vector<std::string> ForModule(const profile::Profile& p);

}  // namespace uht::java::host_keys
