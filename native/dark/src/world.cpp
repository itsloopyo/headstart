// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "world.h"

#include <cstdint>
#include <cstring>

namespace uht::dark::world {
namespace {

using CdeclLookup = int(__cdecl*)(std::uint8_t*);

// NewDark's lookup takes the location in EAX and keeps EBX, ESI and EDI.
int InEax(std::uintptr_t fn, std::uint8_t* at) {
    int cell;
    __asm {
        mov eax, at
        call fn
        mov cell, eax
    }
    return cell;
}

}  // namespace

int CellAt(const found::CellLookup& lookup, const V3& p, int& hint) {
    // The engine's location, laid out as its lookup reads it, the rest zero.
    alignas(4) std::uint8_t at[found::kLocationBytes] = {};
    const float point[3] = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
    const std::int16_t none = -1, first = static_cast<std::int16_t>(hint);
    std::memcpy(at + lookup.point, point, sizeof(point));
    std::memcpy(at + lookup.cell, &none, sizeof(none));
    std::memcpy(at + lookup.hint, &first, sizeof(first));
    const int raw = lookup.inEax ? InEax(lookup.function, at) : reinterpret_cast<CdeclLookup>(lookup.function)(at);
    const int cell = static_cast<std::int16_t>(raw);
    if (cell >= 0) hint = cell;
    return cell;
}

}  // namespace uht::dark::world
