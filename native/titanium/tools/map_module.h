// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace uht::titanium::tools {

// A 32-bit module file laid out as the loader would (headers and each section
// at its RVA, nothing relocated, so absolute addresses are against its
// ImageBase). Throws when the file cannot be read or is not a 32-bit PE.
struct Mapped {
    std::vector<std::uint8_t> bytes;
    std::uint32_t imageBase = 0;
};
Mapped MapModule(const std::wstring& path);

}  // namespace uht::titanium::tools
