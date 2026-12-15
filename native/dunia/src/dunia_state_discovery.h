// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds how the game itself asks whether its rules are in a round of Arcade
// PvP, whose state is the class CFCXGRStateEditorPvPInRound. Far Cry 5 (FC_m64.dll
// 0xad9ca15) asks:
//   call PvP's type getter; mov rcx, [game]; mov rbx, rax; call rules;
//   mov rcx, rax; lea rdx, [rsp + n]; call state's type; mov r8d, [rbx + t];
//   cmp [rax], r8d
// with `rules` being `mov rax, [rcx + a]; test rax, rax; je; mov rax,
// [rax + b]; ret`, and the state read from the rules by `mov rcx, [rcx + c]`.
// The story, co-op, solo Arcade maps and the menus are other classes
// (CGRStateCampaignInGame, CFCXGRStateEditorMapInGame, CGRStateMenu). Nothing
// is pinned per build.
namespace uht::dunia::state {

struct PvpRound {
    std::uintptr_t getter = 0;  // the PvP round's type getter, slot 1 of its vtable (through jumps)
    std::uintptr_t game = 0;    // the global the game object is read from
    std::uint32_t holder = 0;   // game + holder -> what holds the rules
    std::uint32_t rules = 0;    // holder + rules -> the rules
    std::uint32_t state = 0;    // rules + state -> the state they are in
};

struct Result {
    std::optional<PvpRound> found;
    std::string why;
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

std::vector<std::string> Describe(const PvpRound& p, std::uintptr_t base);

// Unknown while any step to the state does not read, as before the game is up.
enum class Round { Unknown, No, Yes };

// Only reads memory, and calls none of the game's code.
Round Read(const cameraunlock::memory::Memory& mem, const PvpRound& p);

}  // namespace uht::dunia::state
