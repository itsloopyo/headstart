// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "image_scan.h"

// Where a Criterion game keeps a value a gate reads, found in its code at
// runtime from a profile's recipe ([values.<name>]); no address is pinned.
namespace uht::criterion::gate_recipes {

// Strings, references and code are counted only in the image's sections the
// game cannot write (scan::Run).

// recipe "pushed_string_store": the code pushes the string `text` (its bytes
// and a 0 found once in the image; push imm32, 68 xx xx xx xx, found once) and
// within `window` bytes after the push stores to the value with `store`
// followed by the value's absolute address. Throws std::runtime_error naming
// the step that found none or more than one.
std::uintptr_t PushedStringStore(const std::vector<scan::Run>& runs, std::string_view text, const scan::Pattern& store, std::size_t window);

// recipe "flag_word": the one dword in the image whose bits (0 to 6) the code
// sets and clears one at a time, or dword [x], bit (83 0D x bit) and
// and dword [x], ~bit (83 25 x ~bit), with the bits it does both to. Throws
// std::runtime_error when no dword or more than one has such a bit, or when
// `mask` names a bit the code does not both set and clear.
struct FlagWord {
    std::uintptr_t address;
    std::uint32_t bits;
};
FlagWord SetAndClearedBits(const std::vector<scan::Run>& runs, std::uint32_t mask);

// recipe "function_store": the one value of the game's that the function
// naming the string `text` moves a register to. The string is found once, its address
// once in the image (the code naming it), the function around that from push
// ebp; mov ebp, esp after int3 to its first ret, and in it the absolute
// stores, mov [x], r32 (89 /r) and mov [x], eax (A3), to an address in the
// image outside the function's own section. Throws std::runtime_error naming the
// step that found none or more than one.
std::uintptr_t FunctionStore(const std::vector<scan::Run>& runs, std::string_view text);

// The class of the object the function naming `text` makes at the most
// places. The string is found once, and every reference to it lies in one
// function: from push ebp; mov ebp, esp after int3 to its first ret followed
// by int3, the next push ebp; mov ebp, esp, or a switch's jump table. Its
// calls (E8 rel32) to a maker count for the maker's class: a maker is a
// function (from its address to such a ret) that calls one constructor, and
// a constructor a function that sets one vtable, mov dword [reg], imm32
// (C7 0r) with the imm32 in the image outside the code's section and its
// first dword an address in the code. Returns the vtable and, for the log,
// every class counted. Throws std::runtime_error when the function, or a
// class made at more places than every other, is not found.
struct MadeClass {
    std::uint32_t vtable;
    std::string counted;
};
MadeClass MostMadeClass(const std::vector<scan::Run>& runs, std::string_view text);

}  // namespace uht::criterion::gate_recipes
