// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image_functions.h"

#include <Windows.h>

#include <algorithm>

namespace uht::rage {

std::vector<FunctionRange> ImageFunctions(std::uintptr_t imageBase) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    const auto* entries = reinterpret_cast<const RUNTIME_FUNCTION*>(imageBase + dir.VirtualAddress);
    std::vector<FunctionRange> out;
    out.reserve(dir.Size / sizeof(RUNTIME_FUNCTION));
    for (std::size_t i = 0; i < dir.Size / sizeof(RUNTIME_FUNCTION); ++i)
        out.push_back({imageBase + entries[i].BeginAddress, imageBase + entries[i].EndAddress});
    std::sort(out.begin(), out.end(), [](const FunctionRange& a, const FunctionRange& b) { return a.begin < b.begin; });
    return out;
}

const FunctionRange* Containing(const std::vector<FunctionRange>& functions, std::uintptr_t at) {
    auto it = std::upper_bound(functions.begin(), functions.end(), at,
                               [](std::uintptr_t a, const FunctionRange& f) { return a < f.begin; });
    if (it == functions.begin()) return nullptr;
    --it;
    return at < it->end ? &*it : nullptr;
}

}  // namespace uht::rage
