// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Searches over the game module's sections, through Memory so the tests can
// plant what they look for.
namespace uht::idt {

// Instructions in `code` that load the address of one of `targets` with
// `lea reg, [rip + disp32]`: the instruction's address and the target.
struct LeaRef {
    std::uintptr_t at = 0;
    std::uintptr_t target = 0;
};
std::vector<LeaRef> RipLeaRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code,
                               const std::unordered_set<std::uintptr_t>& targets);

// rel32 calls (E8) in `code` to one of `targets`: the call's address and the
// target, in address order.
struct CallRef {
    std::uintptr_t at = 0;
    std::uintptr_t target = 0;
};
std::vector<CallRef> RelCallRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code,
                                 const std::unordered_set<std::uintptr_t>& targets);

// The primary vtable of the polymorphic class `name`, from MSVC RTTI: the type
// descriptor ".?AV<name>@@" (or ".?AU" for a struct), the complete object
// locator at offset 0 that names it, and the slot before a vtable that holds
// that locator. 0 when the class has no RTTI (it is not polymorphic).
std::uintptr_t VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name);

// The class whose RTTI describes the object at `object`, by the type
// descriptor its vtable's locator names ("idPresentablePlayer"); empty when
// the first qword is not a vtable with RTTI.
std::string RttiName(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t object);

}  // namespace uht::idt
