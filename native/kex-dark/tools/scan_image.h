// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace uht::kexdark::tools {

// An exe mapped as an image, its sections at their offsets, with none of its
// code run and no relocations applied.
inline std::uintptr_t MapImage(const std::filesystem::path& file) {
    const HMODULE h = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!h) throw std::runtime_error("cannot map " + file.string() + " (error " + std::to_string(GetLastError()) + ")");
    // An image resource's handle carries flags in its low bits.
    return reinterpret_cast<std::uintptr_t>(h) & ~std::uintptr_t{3};
}

}  // namespace uht::kexdark::tools
