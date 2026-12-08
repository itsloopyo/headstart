// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <stdexcept>
#include <string>

#include "code.h"

namespace uht::asura {

// The entry of the function whose code holds `at`. The 64-bit build reads the
// image's exception directory. The 32-bit one has none, so the entry is the
// nearest address before `at` that MSVC's layout and the code both show as
// one: on a 16-byte boundary after int3 (0xCC) padding, decoding straight on
// to `at`, and named somewhere in the image, by a call rel32 or as a 32-bit
// pointer (a vtable slot). A 0xCC inside a function's own code (a disp8 or an
// immediate) fails one of these. Throws when nothing within `reach` passes.
inline source::Va FunctionEntry(const source::Image& image, source::Va at, std::uint32_t reach = 0x8000) {
#ifdef _WIN64
    (void)reach;
    const source::Va f = image.FunctionOf(at);
    if (!f) throw std::runtime_error("no function in the exception directory holds " + source::Hex(at));
    return f;
#else
    for (source::Va start = at & ~source::Va{15}; start + reach > at && image.InCode(start - 1); start -= 16) {
        if (image.Read<std::uint8_t>(start - 1) != 0xCC) continue;
        source::Va p = start;
        while (p < at) {
            const auto i = code::TryDecode(image, p);
            if (!i) break;
            p = i->next;
        }
        if (p != at) continue;
        const auto value = static_cast<std::uint32_t>(start);
        if (!image.CallTargets(start, start + 1).empty() || !image.FindAll(&value, sizeof(value)).empty()) return start;
    }
    throw std::runtime_error("no function entry found within " + std::to_string(reach) + " bytes before " + source::Hex(at));
#endif
}

}  // namespace uht::asura
