// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <unordered_map>

// The game's script commands ("natives"). x64 RAGE registers each one at startup
// with the same three instructions: lea rdx, <handler>; mov rcx, <64-bit hash>;
// call <register>. The game's loader puts that code in place before the game
// runs it, so it is read from the loaded image, never the file. The handler is what a script
// call runs: handler(ctx), ctx holding where the result goes (+0) and the
// arguments (+0x10), eight bytes a value.
namespace uht::rage {

struct NativeTable {
    std::uintptr_t registrar = 0;
    std::unordered_map<std::uint64_t, std::uintptr_t> handlers;
};

// The table, or nothing with `why` set while the registration code is not
// loaded yet. The registrar is the call target the shape reaches most often,
// and it must reach at least `minCount` natives.
std::optional<NativeTable> FindNatives(std::uintptr_t imageBase, std::size_t imageSize, std::size_t minCount,
                                       std::string& why);

// Runs a native that takes no arguments and returns one 8-byte slot.
std::uint64_t CallNoArgs(std::uintptr_t handler);

// CallNoArgs's low four bytes, where a BOOL or an int comes back (a NativeReader).
std::uint32_t ReadNativeLow(std::uintptr_t handler);

// One argument slot: an int, a handle or a BOOL as itself, a float in the low
// four bytes.
std::uint64_t IntArg(std::int64_t v);
std::uint64_t FloatArg(float v);

// Runs a native with up to 16 argument slots; returns the first result slot.
// A Vector3 it hands back through a pointer argument is filled in on return.
std::uint64_t Call(std::uintptr_t handler, std::initializer_list<std::uint64_t> args);

}  // namespace uht::rage
