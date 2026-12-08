// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::rage {

// Runs a native that takes no arguments and returns its result's low four
// bytes: a BOOL or an int.
using NativeReader = std::uint32_t (*)(std::uintptr_t handler);

}  // namespace uht::rage
