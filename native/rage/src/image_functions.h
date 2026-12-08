// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

// The x64 image's functions, as its exception directory (.pdata) lists them.
namespace uht::rage {

struct FunctionRange {
    std::uintptr_t begin = 0, end = 0;
};

// The loaded image's functions, sorted by begin.
std::vector<FunctionRange> ImageFunctions(std::uintptr_t imageBase);

// The function `at` lies in, or null. `functions` is sorted by begin.
const FunctionRange* Containing(const std::vector<FunctionRange>& functions, std::uintptr_t at);

}  // namespace uht::rage
