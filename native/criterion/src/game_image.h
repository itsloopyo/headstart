// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "image_scan.h"

// The game's executable image as the recipes read it (image_scan.h).
namespace uht::criterion::game_image {

// The executable's sections, each copied whole as one run: a page that changes
// its protection while the copy is made fails the read instead of faulting the
// game. The runs point into the copies, so an Image is not copied.
struct Image {
    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    Image(Image&&) = default;
    Image& operator=(Image&&) = default;

    std::vector<std::vector<std::uint8_t>> copies;
    std::vector<scan::Run> runs;
};

// Copies this process's executable image. Throws std::runtime_error naming a
// section that cannot be read whole, or when none can.
Image Copy();

}  // namespace uht::criterion::game_image
