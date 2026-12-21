// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "code.h"
#include "exports.h"
#include "profile.h"

// Hooks on functions the export table types, and calls to them. A handler
// sees the arguments as their bits, the first four as the registers held them
// and the next four as their stack slots (a float's bits in the low 32),
// changes them as it likes, and calls the original with what it is left
// holding.
namespace uht::exported::hooks {

constexpr int kArgs = 8;
// A call the backend makes (Call) passes up to this many.
constexpr int kCallArgs = 12;
constexpr int kSlots = 10;

using Handler = std::uint64_t (*)(int slot, std::uint64_t* args);

// Throws when `count` hooks from slot `first` on do not fit in the kSlots
// there are, before any of them is made.
void Reserve(int first, int count);

// Which registers carry floats, and whether the return does. Throws when no
// detour can stand in: more than `most` arguments (kArgs for a hook, up to
// kCallArgs for a function only called), or one or a return that is not a
// number or a pointer.
std::size_t ShapeOf(const std::vector<Type>& params, const Type& returns, const std::string& name, std::size_t most = kArgs);

// What a hook goes through to reach its function (profile::Patch): the call
// sites to redirect, or the pointers to repoint.
struct Route {
    profile::Patch kind = profile::Patch::Detour;
    std::vector<code::CallSite> sites;
    std::vector<std::uintptr_t> pointers;
};

// Hooks the function at `address` through `slot` along `route`.
void Hook(int slot, std::uintptr_t address, const Route& route, std::size_t shape, Handler handler, const std::string& name);

// Detours the function at `address` through `slot` (each slot once).
void Detour(int slot, std::uintptr_t address, std::size_t shape, Handler handler, const std::string& name);

#if defined(_WIN64)
// Detour for a function of up to kCallArgs arguments: the handler sees
// kCallArgs, the last eight as the stack slots held them, and the original is
// handed all of them back.
void DetourWide(int slot, std::uintptr_t address, std::size_t shape, Handler handler, const std::string& name);
#endif

// Where a call that is not to go through `slot`'s hook goes: the detoured
// function's own first bytes, moved aside, or the function itself where its
// callers or pointers were redirected.
std::uintptr_t Original(int slot);

// Points every call in `sites` at `slot`'s handler, for a function whose own
// first bytes a detour cannot move; the function itself is left as it is.
void Redirect(int slot, std::uintptr_t function, const std::vector<code::CallSite>& sites, std::size_t shape, Handler handler,
              const std::string& name);

// Points every pointer in `pointers` (a vtable's entries) at `slot`'s
// handler; the function itself is left as it is.
void Repoint(int slot, std::uintptr_t function, const std::vector<std::uintptr_t>& pointers, std::size_t shape, Handler handler,
             const std::string& name);

// Where the call a handler stands in for returns to, in the game's code. Read before the handler
// calls anything: a hooked call inside it takes its place. Not for DetourWide.
std::uintptr_t ReturnsTo();

// The hooked function itself, with `args`; its integer return, or a float
// return's bits.
std::uint64_t CallOriginal(int slot, const std::uint64_t* args);

// Calls the function at `address` with the `count` (at most kCallArgs)
// arguments in `args`. The call is not guarded: a fault inside the game's
// code is the game's.
std::uint64_t Call(std::uintptr_t address, std::size_t shape, const std::uint64_t* args, std::size_t count = kArgs);

// Calls the member function at `address` on the object `args[0]`, as Call,
// once the object's first word reads; nothing when it does not, as for an
// object the game has let go of.
std::optional<std::uint64_t> CallOn(std::uintptr_t address, std::size_t shape, const std::uint64_t* args, std::size_t count = kArgs);

// Whether `params` are a member function's, `this` first.
bool IsMember(const std::vector<Type>& params);

// CallOn for a member function's `params` on an object, else Call: a null
// `this` is one the profile passes on purpose (args = ["null", ...]).
std::optional<std::uint64_t> CallFor(std::uintptr_t address, const std::vector<Type>& params, std::size_t shape, const std::uint64_t* args,
                                     std::size_t count = kArgs);

}  // namespace uht::exported::hooks
