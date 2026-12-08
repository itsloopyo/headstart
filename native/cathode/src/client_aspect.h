// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

namespace uht::cathode {

// The game window's client width over height, finding the window again when
// the one it had is gone or too small; nothing without one. Main thread.
std::optional<double> ClientAspect();

}  // namespace uht::cathode
