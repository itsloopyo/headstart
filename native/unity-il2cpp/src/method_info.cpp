// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "method_info.h"

#include <cstring>

namespace uht::il2cpp {

bool FindMethodShape(const void* method, const MethodFacts& facts, MethodShape& out, std::string& why) {
    const auto* words = static_cast<const void* const*>(method);
    const auto* bytes = static_cast<const std::uint8_t*>(method);
    std::size_t nameAt = 0;
    int names = 0;
    for (std::size_t n : {std::size_t{2}, std::size_t{3}}) {
        if (words[n] == facts.name && words[n + 1] == facts.klass && words[n + 2] == facts.returnType) {
            nameAt = n;
            ++names;
        }
    }
    if (names != 1) {
        why = "the name, class and return type the exports give sit in a row at " + std::to_string(names) +
              " of words 2 and 3 of the MethodInfo";
        return false;
    }
    // Three pointers after the return type in the builds read (V Rising, Trailmakers: the token at +0x48 by
    // il2cpp_method_get_token); fewer are looked at too, and a place reading back for two of them refuses.
    std::size_t tokenAt = 0;
    int tails = 0;
    for (std::size_t k = 1; k <= 3; ++k) {
        const std::size_t at = (nameAt + 3 + k) * sizeof(void*);
        std::uint32_t token = 0;
        std::uint16_t flags = 0, iflags = 0;
        std::memcpy(&token, bytes + at, sizeof(token));
        std::memcpy(&flags, bytes + at + 4, sizeof(flags));
        std::memcpy(&iflags, bytes + at + 6, sizeof(iflags));
        // The slot (16 bits) sits between the implementation flags and the parameter count.
        if (token == facts.token && flags == facts.flags && iflags == facts.iflags && bytes[at + 10] == facts.paramCount) {
            tokenAt = at;
            ++tails;
        }
    }
    if (tails != 1) {
        why = "the token, flags and parameter count the exports give read back at " + std::to_string(tails) +
              " places after the MethodInfo's return type";
        return false;
    }
    // The bit flags are the byte after the parameter count.
    const std::size_t end = tokenAt + 12;
    out.size = (end + sizeof(void*) - 1) / sizeof(void*) * sizeof(void*);
    out.virtualPointer = nameAt == 3;
    return true;
}

}  // namespace uht::il2cpp
