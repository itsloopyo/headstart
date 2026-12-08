// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

// Finding the game's code by the bytes it is made of, in LANoire.exe's own
// image, wherever ASLR put it. A pattern that matches nowhere, or more than
// once, is an error that names it: a patch that moved the code is reported,
// never guessed at.
namespace uht::bondi::scan {

struct Image {
    std::uintptr_t base = 0;
    std::size_t size = 0;

    // Written so an address near the top of the address space (a null vtable
    // less 4) cannot wrap round into the image.
    bool Holds(std::uintptr_t p, std::size_t n) const { return p >= base && n <= size && p - base <= size - n; }
};

// The game's executable as it is mapped. Throws when its range cannot be read.
Image Exe();

// The one place `pattern` matches in `image`. Throws std::runtime_error naming
// `what` when it matches nowhere or more than once.
std::uint8_t* Unique(const Image& image, const char* what, std::string_view pattern);

// Every place `pattern` matches, up to `max`; max + 1 when there are more.
int All(const Image& image, std::string_view pattern, std::uint8_t** found, int max);

// Where the rel32 call or jump at `insn` goes.
inline std::uint8_t* RelTarget(std::uint8_t* insn) {
    std::int32_t rel;
    std::memcpy(&rel, insn + 1, 4);
    return insn + 5 + rel;
}

// The 32-bit address held at `at`.
inline std::uintptr_t Address(const std::uint8_t* at) {
    std::uint32_t v;
    std::memcpy(&v, at, 4);
    return v;
}

// The actor list global: *(*list + player) is the player's actor. Found once
// and kept for every part that asks.
struct Actors {
    std::uint8_t** list = nullptr;
    std::uint32_t player = 0;
};
const Actors& ActorList(const Image& image);

// Where an actor keeps its world rows (right, up, forward, position), read off
// its transform setter. Found once and kept for every part that asks.
std::uint32_t ActorRows(const Image& image);

// The MSVC RTTI name of a polymorphic object of the game's: vtable[-1] is its
// complete object locator, whose +0xC is the type descriptor, whose name is at
// +8. "?" when any of those is not in the image, "none" for no object.
const char* ClassName(const Image& image, const void* object);

}  // namespace uht::bondi::scan
