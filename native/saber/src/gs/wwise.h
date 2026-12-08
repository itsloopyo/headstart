// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::saber::gs {

// FNV-1 of the lower-cased name: a Wwise short ID.
inline std::uint32_t WwiseShortId(const char* name) {
    std::uint32_t hash = 2166136261u;
    for (const char* c = name; *c; ++c) {
        const char lower = (*c >= 'A' && *c <= 'Z') ? static_cast<char>(*c + ('a' - 'A')) : *c;
        hash *= 16777619u;
        hash ^= static_cast<std::uint8_t>(lower);
    }
    return hash;
}

}  // namespace uht::saber::gs
