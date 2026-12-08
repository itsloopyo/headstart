// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

// A game DLL on disk laid out at its section addresses in memory this process
// owns, with its relocations applied, so vtable entries hold this copy's
// addresses. None of its code runs. Throws std::runtime_error naming what is
// wrong with the file.
namespace uht::cry::tools {

std::uintptr_t MapImage(const std::wstring& path);

}  // namespace uht::cry::tools
