// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Whether the player's sights are up, where the camera update is not read
// (Far Cry 4, Primal): the camera picks the eye's offset from the weapon's
// ironsight or hip offset by a byte of a block of the pawn's, as Far Cry 2's
// does by a bit (dunia_pawn_camera_discovery.h SightsX86). Far Cry 4 (FC64.dll
// 0x8828e0) and Primal (FCPrimal.exe 0x45d45f0):
//   mov rsi, rcx; call pawn; mov rbx, rax; test rax, rax; je out; ...
//   mov rcx, rbx; call block; lea rdx, [rsp+0x20]; mov rcx, rdi;
//   cmp byte [rax+0x17d or 0x185], 0; je hip; call ironsight;
//   movss xmm0, [rax]; movss xmm1, [rax+4]; movss xmm2, [rax+8]; jmp add
//   hip: call hip; the same three loads, then on to add
//   add: addss xmm0, [rsi+d]; addss xmm1, [rsi+d+4]; addss xmm2, [rsi+d+8]
// with block `mov rax, [rcx+0x70 or 0x78]; add rax, 0x1e0; ret`. Nothing is
// pinned per build.
namespace uht::dunia::sights {

struct Pick {
    std::uintptr_t function = 0;  // (component, ...), the eye offset's pick
    std::uintptr_t pawn = 0;      // (component) -> the pawn, 0 for none
    std::uintptr_t block = 0;     // (pawn) -> the block the byte is in
    // The block is the object at +holder of the pawn, +offset in; the pick
    // asks for it only with a weapon in hand, so the object may be missing.
    std::uint32_t holder = 0, offset = 0;
    std::uint32_t at = 0;         // the byte, set while the sights are up
    std::uintptr_t test = 0;      // the `cmp byte [rax+at], 0`, rax the block
};

struct Result {
    std::optional<Pick> found;
    std::string why;
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

std::vector<std::string> Describe(const Pick& p, std::uintptr_t base);

}  // namespace uht::dunia::sights
