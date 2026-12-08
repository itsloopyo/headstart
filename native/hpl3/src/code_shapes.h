// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// What a short function the engine registered does, read off its instructions:
// the member an accessor reads, the bytes a setter raises, where a wrapper hands
// on to. Each returns nothing when the body is not that shape, which is how a
// wrong pairing or a changed accessor is caught. CallersOf searches all of the
// code instead.
namespace uht::hpl3 {

std::optional<std::uint32_t> FloatGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);    // movss xmm0,[rcx+d]; ret
std::optional<std::uint32_t> AddressGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);  // lea rax,[rcx+d]; ret
std::optional<std::uint32_t> PointerGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);  // mov rax,[rcx+d]; ret
std::optional<std::uint32_t> IntGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);      // mov eax,[rcx+d]; ret

// The bytes a setter raises: every `mov byte/word [this+d], imm` with a non-zero
// byte, up to its return or a jump out, where `this` is rcx or a register rcx was
// copied into, with any constant it was moved on by.
std::vector<std::uint32_t> RaisedBytes(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);

// The member a function hands out the address of, built from its object:
// the first `lea r64, [this + d]`, where `this` is rcx or a register rcx was
// copied into. A script wrapper that allocates an iterator over a member list
// takes the list's address this way.
std::optional<std::uint32_t> MemberAddressTaken(const cameraunlock::memory::Memory& mem, std::uintptr_t fn);

// A forwarding thunk's single call or jump target (a script wrapper that hands
// its object on), or `fn` itself when it is not one.
std::uintptr_t Forwarded(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn);

// The member function behind a wrapper that takes its object as its last of
// `args` integer arguments: nothing but register moves that put the last
// argument in rcx and move each other one register on, then a tail jump.
// Nothing when `fn` is not that shape.
std::optional<std::uintptr_t> ObjectLastTarget(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, int args);

// Direct `call rel32` sites in the code that target `fn`.
std::vector<std::uintptr_t> CallersOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn);

}  // namespace uht::hpl3
