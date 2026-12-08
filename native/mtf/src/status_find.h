// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "dti.h"
#include "image.h"

// The bit of a player's status the game sets while one of some actions plays
// ("player.status(<action class>, ..., !<action class>)").
//
// Resident Evil 6 clears a uPlayer's status dwords as an action starts
// (BH6.exe 0xA75530), and the action's own functions then set its bits through
// a setter each dword has: `mov eax, [esp+4]; or [ecx+4E68h], eax; ret 8`
// (0xA45EC0; its siblings at 0xA45ED0 and 0xA45EE0 set +0x4E6C and +0x4E70).
// Read 2026-12-06. Found in 32-bit code only.
namespace uht::mtf::status {

struct Flag {
    std::uint32_t offset = 0;
    std::uint32_t mask = 0;
};

// How many slots of an action's vtable are read, and how far into each function.
inline constexpr int kActionSlots = 16;
inline constexpr std::uintptr_t kActionSpan = 0x1000;

// The one status bit that the same vtable slot of every class in `set` sets
// and that slot of no class in `clear` does. A slot that gives none is passed
// over. Throws when a class is missing or has no vtable, when no slot gives a
// bit, when they give more than one between them, or when it lies past `size`,
// the player's size.
Flag Find(const image::Image& img, const dti::Registry& reg, const std::vector<std::string>& set, const std::vector<std::string>& clear,
          std::uint32_t size);

}  // namespace uht::mtf::status
