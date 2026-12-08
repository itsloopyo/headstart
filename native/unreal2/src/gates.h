// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// What holds the pose off this frame: the engine's own pause and view target,
// then the profile's [[gate]] list.
namespace uht::ue2::gates {

// Why the pose is held off the frame being drawn; empty when it applies.
std::string HeldBy();

}  // namespace uht::ue2::gates
