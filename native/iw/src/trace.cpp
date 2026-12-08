// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "trace.h"

#include <cstdint>
#include <cstring>

namespace uht::iw::trace {
namespace {

// The player is entity 0 in a single-player game.
constexpr unsigned kPlayerEntity = 0;

// The game's results, read at the fraction and the normal discovery found.
struct Results {
    unsigned char bytes[found::kTraceResultsRoom];

    float At(std::uint32_t offset) const {
        float f;
        std::memcpy(&f, bytes + offset, sizeof f);
        return f;
    }
    void Set(std::uint32_t offset, float f) { std::memcpy(bytes + offset, &f, sizeof f); }
};

Hit Read(const found::Trace& t, const Results& r) {
    Hit hit;
    hit.fraction = r.At(t.fraction);
    hit.normal = {r.At(t.normal), r.At(t.normal + 4), r.At(t.normal + 8)};
    return hit;
}

#ifndef _WIN64
// The skip record the game's builder fills: 12 bytes, kept in 16 for room.
struct Skip {
    unsigned char bytes[16];
};
#endif

}  // namespace

#ifdef _WIN64
// results, start, end, the entity to skip, the contents mask, and the pointer
// "bullettrace" passes as null.
using TraceFn = void (*)(void* results, const float* start, const float* end, std::uint32_t skip, std::uint32_t mask, void* none);

Hit Line(const found::Trace& t, const V3& start, const V3& end) {
    const float from[3] = {static_cast<float>(start.x), static_cast<float>(start.y), static_cast<float>(start.z)};
    const float to[3] = {static_cast<float>(end.x), static_cast<float>(end.y), static_cast<float>(end.z)};
    Results results{};
    results.Set(t.fraction, 1);
    reinterpret_cast<TraceFn>(t.trace)(&results, from, to, kPlayerEntity, t.mask, nullptr);
    return Read(t, results);
}
#else

Hit Line(const found::Trace& t, const V3& start, const V3& end) {
    const float from[3] = {static_cast<float>(start.x), static_cast<float>(start.y), static_cast<float>(start.z)};
    const float to[3] = {static_cast<float>(end.x), static_cast<float>(end.y), static_cast<float>(end.z)};
    Results results{};
    results.Set(t.fraction, 1);
    Skip skip{};
    std::uint32_t mask = t.mask, f0 = t.flags[0], f1 = t.flags[1], f2 = t.flags[2];
    std::uint32_t entity = kPlayerEntity;
    std::uintptr_t skipFn = t.skip, traceFn = t.trace, zero = t.zero;
    const float* fromP = from;
    const float* toP = to;
    Results* resultsP = &results;
    Skip* skipP = &skip;
    // Both take their first arguments in registers, which no calling
    // convention C++ can name: the skip's builder the entity in edx and the
    // record in ecx, the trace the results in edi and the box's mins in eax,
    // the rest on the stack for the caller to pop. pushad keeps every register
    // the compiler holds across the calls.
    __asm {
        pushad
        mov edx, entity
        mov ecx, skipP
        call skipFn
        push f2
        push f1
        push f0
        push mask
        push skipP
        push toP
        push zero
        push fromP
        mov eax, zero
        mov edi, resultsP
        call traceFn
        add esp, 0x20
        popad
    }
    return Read(t, results);
}
#endif

}  // namespace uht::iw::trace
