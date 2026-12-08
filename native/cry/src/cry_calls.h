// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "cry_code.h"

// The virtual calls a function makes on its way through, with where each
// call's object and integer argument came from, for discovery rules that read
// a chain of interface calls off the game's own code (cry_actor.h). The code
// is followed straight on from the entry, through conditional branches as if
// not taken and along unconditional jumps forward, until it returns.
namespace uht::cry::calls {

// What a register holds, in terms of the function's entry: an argument
// register as it came in, the pointer a module global holds, the result of
// one of the calls (by its index in Calls), or a pointer read from memory
// anywhere else, told apart by the address of the instruction that read it.
// `off` is a pointer adjustment (`lea rcx, [rbx + 0x508]`, `add rdi, 8`). A
// loaded pointer also keeps what it was read off and where (`objKind`, `objOf`
// and `objOff`, that object's own adjustment plus the displacement), so a call
// through it as a vtable knows its object.
struct Val {
    enum class Kind : std::uint8_t { Unknown, Arg, Global, Result, Loaded };
    Kind kind = Kind::Unknown;
    std::int64_t of = 0;  // the argument register, the global, the call's index or the reading instruction
    std::int32_t off = 0;
    Kind objKind = Kind::Unknown;
    std::int64_t objOf = 0;
    std::int32_t objOff = 0;
    bool operator==(const Val&) const = default;
    // The same object at the same adjustment, wherever each was read off.
    bool Same(const Val& o) const { return kind == o.kind && of == o.of && off == o.off; }
};

struct Call {
    std::uintptr_t at = 0;
    std::uint8_t len = 0;    // the call instruction's length
    std::uint32_t slot = 0;  // the vtable byte offset called
    Val object;              // what the vtable was read off, at its adjustment
    Val self;                // rcx at the call
    Val arg;                 // rdx (or edx) at the call
    bool OnItsObject() const { return self.kind != Val::Kind::Unknown && self.Same(object); }
};

// The calls of the function at `fn`, at most `count` instructions in; nothing
// when the code does not decode before it returns. A call through a register
// that holds no loaded pointer is not listed, and its result is unknown.
std::optional<std::vector<Call>> Calls(const Module& m, std::uintptr_t fn, int count);

// Whether `v` is the result of call `k`, unadjusted.
inline bool IsResult(const Val& v, std::size_t k) {
    return v.kind == Val::Kind::Result && v.of == static_cast<std::int64_t>(k) && v.off == 0;
}

}  // namespace uht::cry::calls
