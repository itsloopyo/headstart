// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "profile.h"

// Why the profile's [[gate]]s hold the pose this frame, from the values their
// paths read. `read` gives a path's value, or nothing when it does not read
// (a script function that gave no number).
namespace uht::asura::gates {

using Gate = uht::profile::BasicGate<profile::Path>;
using ReadFn = std::function<std::optional<double>(const profile::Path&)>;

// The first gate that holds: its reason, or "" when none does.
std::string Held(const std::vector<Gate>& gates, const ReadFn& read);

// Whether any of `paths` reads non-zero (the sights are up).
bool Any(const std::vector<profile::Path>& paths, const ReadFn& read);

}  // namespace uht::asura::gates
