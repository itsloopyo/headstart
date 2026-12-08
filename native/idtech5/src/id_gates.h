// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "id_path.h"
#include "profile_shared.h"

// A profile's [[gate]]s, bound to the build's type tables, and the hold they
// put on the head pose.
namespace uht::idt {

using Gate = uht::profile::BasicGate<Path>;

struct BoundGate {
    Gate gate;
    BoundPath path;
    std::vector<BoundPath> unless;
    std::vector<BoundPath> unlessAny;
};

// What a bound path reads now, nothing when it does not read.
using PathReader = std::function<std::optional<double>(const BoundPath&)>;

// Whether the path reads, and reads other than 0.
bool ReadsTruthy(const PathReader& read, const BoundPath& path);

// The reason the first gate that holds the pose gives; empty when none does.
// A path that does not read holds as the gate's `unreadable` says, and the
// reason then names it. Class and view_near gates are refused at load and
// never hold here.
std::string GateHold(const std::vector<BoundGate>& gates, const PathReader& read);

}  // namespace uht::idt
