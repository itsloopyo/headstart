// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "game_rules.h"
#include "hit_layout.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {

struct ClientAccess {
    std::uint32_t LevelOwner = 0;
    std::uint32_t LevelReference = 0;
    // Within the level reference, as the client's level getter reads them: a
    // byte that is 1 while it holds a level, a pointer to a byte that is 1
    // while that level is live, and the level.
    std::uint32_t LevelHeld = 0;
    std::uint32_t LevelLive = 0;
    std::uint32_t Level = 0;
    std::uint32_t LocalPlayerGetter = 0;
    std::uint32_t LocalPlayerReference = 0;
    // How many bytes of the local player reference the weak entity helper the
    // getter calls reads.
    std::uint32_t LocalPlayerReferenceBytes = 0;
    std::uint32_t MultiplayerSlot = 0;
    std::uint32_t PrimaryFlag = 0;
    std::uint32_t Game = 0;
    std::uint32_t ServerInterface = 0;
    std::uint32_t ServerSlot = 0;
};

struct LevelAccess {
    std::uint32_t DataReference = 0;
    std::uint32_t Data = 0;
    // The game rules as the level's own game rule getters' callers read them,
    // with Vector the rule vector's offset in the level data.
    RuleLayout Rules;
    std::uint32_t MultiplayerFlag = 0;
    std::uint32_t PlayerList = 0;
    // Where in the player list its element count is, as the callers of the
    // level's player list getter read it.
    std::uint32_t PlayerCountAt = 0;
};

// What code reads first from what a virtual getter returns, when it reads it
// as a count: the getter's slot and the field. The slot is an offset into
// whichever vtable the call went through.
//   mov rax, [object]; mov rax, [rax + Slot]; ... call [rip + guard]
//   cmp qword [rax + Field], 0      (empty())
//   or mov r32, [rax + Field]       (size() narrowed to an int)
struct CountRead {
    std::uint32_t Slot = 0;
    std::uint32_t Field = 0;
};

// The read whose slot load starts at `at` in the `available` bytes of `code`,
// just after the vtable load, or nothing when the code there is not one.
std::optional<CountRead> DecodeCountRead(const unsigned char* code, std::size_t available, std::size_t at);

// Every count read in .text.
std::vector<CountRead> ResolveCountReads(const ModuleImage& image);

struct HitResultAccess {
    // The level member pointing at its pick along the clean aim.
    std::uint32_t Member = 0;
    // sizeof(HitResult): the level hands out the liquid pick one HitResult on.
    std::uint32_t Bytes = 0;
    // Where the fields the mod reads are, as the getter's own callers confirm.
    HitLayout Layout;
};

// What the level data getter reads off the level it is called on: the reference
// whose first byte it checks, and the data it returns.
struct LevelDataRead {
    std::uint32_t Reference = 0;
    std::uint32_t Data = 0;

    bool operator==(const LevelDataRead&) const = default;
};

// The read the getter at `code`, with `available` bytes, makes:
//   assert(level[Reference] != null && *level[Reference] != 0)
//   return level[Data]
// Read by following it, not by its bytes: how a failed assert is compiled
// changes from build to build. A path that traps or calls is taken for a failed
// assert; nothing when any other does something else, or when two differ.
std::optional<LevelDataRead> DecodeLevelData(const unsigned char* code, std::size_t available);

bool ResolveClientAccess(const ModuleImage& image, const void* vtable, ClientAccess& out);
// `rules` is what ResolveGameRules found; the level's getters among those
// slots (the level data getter, or a getter of a member of the level data)
// must all put the rules in one place in the level data, laid out alike.
// `counts` is what ResolveCountReads found; those behind the level's player
// list getter (mov rax, [rcx + PlayerList]; ret) must all read one field.
bool ResolveLevelAccess(const ModuleImage& image, const void* vtable, const ClientAccess& client,
                        const std::vector<RulesGetter>& rules, const std::vector<CountRead>& counts,
                        LevelAccess& out);
// Read off the getter pair the level's vtable carries for its pick and the
// liquid pick: mov rax, [rcx + member]; ret, and mov eax, size;
// add rax, [rcx + member]; ret. The layout is `evidence`'s, once the pick
// getter's callers confirm it, and must fit in the HitResult.
bool ResolveHitResult(const ModuleImage& image, const void* vtable, const HitEvidence& evidence,
                      HitResultAccess& out);

bool ResolveServerAccess(const ModuleImage& image, const void* vtable,
                         std::uint32_t slot, std::uint32_t& member);

}  // namespace uht::bedrock::discovery
