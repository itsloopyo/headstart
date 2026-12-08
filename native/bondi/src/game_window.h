// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

namespace uht::bondi {

// A visible top-level window of this process that no other window owns, or
// null while the game shows none.
HWND GameWindow();

}  // namespace uht::bondi
