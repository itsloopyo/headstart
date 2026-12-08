// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "symbols.h"

// Detours for functions the PDB gives the signature of. A handler sees the
// arguments as their bits, the first four as the registers held them and the
// next four as their stack slots (a float's bits in the low 32), changes them
// as it likes, and calls the original with what it is left holding.
namespace uht::pdb::detour {

constexpr int kArgs = 8;
constexpr int kSlots = 12;

using Handler = std::uint64_t (*)(int slot, std::uint64_t* args);

struct Target {
    std::uintptr_t address = 0;
    std::vector<Type> params;
    std::size_t shape = 0;  // which float registers it takes and whether it returns a float
};

// `signature`'s parameters and the detour that stands in for it. Throws when
// none can: more than eight arguments, or one or a return that is not a number
// or pointer.
Target Hookable(const Symbols& s, const Type& signature, const std::string& name);
// Hookable for the function `function` is, at its address.
Target HookableAt(const Symbols& s, const Symbol& function, const std::string& name);

// Detours `target` through slot `slot` (each slot once) to `handler`.
void Install(int slot, const Target& target, Handler handler, const std::string& name);

// The detoured function itself, with `args`; its integer return, or a float
// return's bits.
std::uint64_t CallOriginal(int slot, const std::uint64_t* args);

// Calls the function at `target.address` with `args`, passed as a hook passes
// them on; its integer return, or a float return's bits.
std::uint64_t Call(const Target& target, const std::uint64_t* args);

}  // namespace uht::pdb::detour
