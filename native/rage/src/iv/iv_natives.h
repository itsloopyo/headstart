// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

#include "native_read.h"

// The 32-bit RAGE games' script commands ("natives"), registered at startup
// in one of two ways. GTA IV calls push <handler>; push <hash>; call
// <register>, and its handlers take a context holding where the result goes
// (+0), the argument count (+4) and the arguments (+8). Max Payne 3 keeps each
// handler in a static cell, filled just before the call that hands the cell
// over: mov dword [cell + 4], <handler>; ...; push <cell>; push <hash>; call
// <register>, and its handlers take a context holding where the result goes at
// +4 and the arguments at +0xc. A handler is void __cdecl(Context*), four
// bytes a value. The game's loader puts that code in place before it runs, so
// the table is read from the loaded image.

namespace uht::rage::iv {

enum class Registration {
    Direct,  // push handler; push hash; call (GTA IV)
    Cell,    // the handler stored in a cell, the cell pushed (Max Payne 3)
};

struct NativeTable {
    std::uintptr_t registrar = 0;
    Registration registration = Registration::Direct;
    std::unordered_map<std::uint32_t, std::uintptr_t> handlers;
};

// The table, or nothing with `why` set while the registration code is not
// loaded yet. The registrar is the call target either shape hands the most
// natives, and it must reach at least `minCount`. Its natives are taken as
// cells when every call to it has the cell's store before it, and as direct
// handlers when none has. It throws when only some have.
std::optional<NativeTable> FindNatives(std::uintptr_t imageBase, std::size_t imageSize, std::size_t minCount,
                                       std::string& why);

// The same over a copy of the image, for tests: `image` is laid out as loaded
// at `imageBase`.
std::optional<NativeTable> FindNativesIn(const std::uint8_t* image, std::size_t size, std::uintptr_t imageBase,
                                         std::size_t minCount, std::string& why);

// Runs a native that takes no arguments and returns one 4-byte value, with
// GTA IV's context (Registration::Direct).
std::uint32_t CallNoArgs(std::uintptr_t handler);

// The same with Max Payne 3's context (Registration::Cell).
std::uint32_t CallNoArgsCell(std::uintptr_t handler);

// The reader for natives registered the way `r` names.
NativeReader ReaderFor(Registration r);

}  // namespace uht::rage::iv
