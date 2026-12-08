// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>

#include "image_scan.h"

namespace uht::bedrock::discovery {

struct CodeMask {
    std::size_t Offset;
    std::size_t Size;
};

struct CodeContract {
    std::size_t Size;
    std::uint64_t Hash;
    std::initializer_list<CodeMask> Masks;
};

inline bool MatchesContract(const unsigned char* code, std::size_t available,
                            const CodeContract& contract) {
    if (available < contract.Size) {
        return false;
    }
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < contract.Size; ++i) {
        unsigned char value = code[i];
        for (const CodeMask& mask : contract.Masks) {
            if (i >= mask.Offset && i - mask.Offset < mask.Size) {
                value = 0;
                break;
            }
        }
        hash = (hash ^ value) * 1099511628211ULL;
    }
    return hash == contract.Hash;
}

// A function found by a short run of its own bytes, `Anchor`, which sits
// `AnchorAt` bytes into it, and then matched from its start against
// `Contract`.
struct AnchoredContract {
    const char* Name;
    const void* Anchor;
    std::size_t AnchorSize;
    std::size_t AnchorAt;
    CodeContract Contract;
};

// The RVA of the one function in .text that matches, logged by `Name`, or
// nothing when none or several do.
std::optional<std::uint32_t> FindUnique(const ModuleImage& image, const AnchoredContract& f);

}  // namespace uht::bedrock::discovery
