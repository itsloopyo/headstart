// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// A value of the game's state, read each frame, or an object of the game's
// that is found again each time. CryEngine has no reflection to name it by, so
// discovery spells the way there: the pointer in the module global at `root`,
// then each step in turn.
//
//   read 0x280       the pointer at +0x280 of the current one
//   vcall 0x78       the current object's virtual function at that vtable byte
//                    offset, called with no argument; its result is the next
//   vcall 0x70 4     the same with one integer argument
//   call 0x14DBD20   the module function at that RVA, called on the current one
//   vcall 0xB0 on #0             called on an earlier link instead: #0 is the
//                                root's pointer, #k what step k gave
//   vcall 0x78 with #3           its one integer argument is what step 3 gave
//   vcall 0xC0 (int)             its result is a signed 32-bit integer
//
// A call's result is a pointer, or a bool when it is the last step, unless the
// step says it is an integer. Every function called must be in the code of one
// of the modules the chain is read with, so a slot that leads out of them is
// refused rather than called.
namespace uht::cry::value {

struct Step {
    enum class Kind { Read, VCall, Call };
    Kind kind = Kind::Read;
    std::uint32_t offset = 0;  // the field, the vtable byte offset or the RVA
    std::optional<std::int64_t> arg;
    // The earlier link a vcall or call is made on, and the earlier link its one
    // integer argument is, in place of the current one and `arg`.
    std::optional<std::uint8_t> on;
    std::optional<std::uint8_t> argOf;
    // The last call's result is a signed 32-bit integer (IActor::GetHealth).
    bool int32 = false;

    bool operator==(const Step&) const = default;
};

struct Chain {
    std::uint32_t root = 0;
    std::vector<Step> steps;

    bool operator==(const Chain&) const = default;
};

// The chain as the steps above spell it, for the log.
std::string Text(const Chain& c);

// The value, or nothing when a pointer on the way is null or does not read, or
// a function to call is not in `code`. A call's result is its low byte when it
// is last (a bool), the whole register otherwise.
std::optional<double> Read(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const cameraunlock::memory::ModuleMap& code, const Chain& c);
// The same where the functions called may be in any of `code` (Crysis: the
// framework in CryAction.dll, the actor and the weapon in CryGame.dll).
std::optional<double> Read(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const std::vector<cameraunlock::memory::ModuleMap>& code, const Chain& c);

// The object the chain leads to, or 0 when a link on the way is null or does
// not read.
std::uintptr_t Object(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const cameraunlock::memory::ModuleMap& code, const Chain& c);

}  // namespace uht::cry::value
