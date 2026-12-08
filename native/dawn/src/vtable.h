// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// A vtable slot of the game's pointed at a function of the backend's.
namespace uht::dawn::vtable {

// A game function reached through a vtable slot: `this` and three more
// arguments in registers, and two stack slots handed on unread in case it
// takes them.
using SlotFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);

// Puts `with` in slot `slot` of the vtable at RVA `vtable`, having first put
// what was there in `original`; `what` names it in the log and in the error.
// Throws when the slot cannot be written.
void Patch(std::uintptr_t moduleBase, std::uint32_t vtable, int slot, SlotFn with, SlotFn& original, const char* what);

}  // namespace uht::dawn::vtable
