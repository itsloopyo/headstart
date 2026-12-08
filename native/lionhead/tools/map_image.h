// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::lionhead::tools {

// Maps a copy of a 32-bit exe as the loader would, wherever there is room,
// and points code::Bytes at it. Returns the exe's own base, the addresses its
// code names. Throws when the file cannot be read or is not a 32-bit PE.
std::uintptr_t MapImage(const char* path);

}  // namespace uht::lionhead::tools
