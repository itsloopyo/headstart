// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player.h"

#include <Windows.h>

#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "steady_clock.h"

namespace uht::frostbite::player {
namespace {

namespace log = ::cameraunlock::logging;

using FindPlayerFn = std::uintptr_t(__fastcall*)(std::uintptr_t manager, std::uint32_t index);
using CharacterFn = std::uintptr_t(__fastcall*)(std::uintptr_t player);
using BoneFn = bool(__fastcall*)(std::uintptr_t bones, std::uint32_t hash, float* out, bool flag);

// How far into the character an animatable is looked for, as a pointer or held in place.
constexpr std::uint32_t kAnimatableReach = 0x1000;
// How often a character whose animatable was not found is looked through again: it may be attached after the
// character is made.
constexpr double kRescanMs = 1000;
// How many supers a ClassInfo chain is followed through before it is taken to be no animatable.
constexpr int kSuperReach = 32;
enum class Read { Ok, NoContext, NoManager, NoPlayer, NoCharacter, Fault };

struct State {
    std::uintptr_t module = 0, end = 0;
    found::Player player;
    // The character the animatable was last looked for in, and where it was found: its offset, and whether the
    // character holds a pointer to it there or holds it in place.
    std::uintptr_t character = 0;
    bool haveAnimatable = false;
    std::uint32_t animatableOffset = 0;
    bool animatablePointed = false;
    double scannedMs = 0;
    bool saidMissing = false;
};
State* g = nullptr;

bool InImage(std::uintptr_t p) { return p >= g->module && p < g->end; }

// Whether `object` is a ClientAntAnimatableEntity or of a class made from one: its vtable's slot 0 is the stub
// that returns its ClassInfo (lea rax, [ClassInfo]; ret), and that class or one of its supers is the animatable's.
// Every read is of the game's image or guarded by the caller.
bool IsAnimatable(std::uintptr_t object) {
    const std::uintptr_t vtable = *reinterpret_cast<const std::uintptr_t*>(object);
    if (!InImage(vtable) || !InImage(vtable + 8)) return false;
    const std::uintptr_t getType = *reinterpret_cast<const std::uintptr_t*>(vtable);
    if (!InImage(getType) || !InImage(getType + 8)) return false;
    const auto* stub = reinterpret_cast<const std::uint8_t*>(getType);
    if (stub[0] != 0x48 || stub[1] != 0x8D || stub[2] != 0x05 || stub[7] != 0xC3) return false;
    std::int32_t rel;
    std::memcpy(&rel, stub + 3, 4);
    std::uintptr_t ci = getType + 7 + rel;
    const std::uintptr_t want = g->module + g->player.animatable;
    for (int i = 0; i < kSuperReach && InImage(ci); ++i) {
        if (ci == want) return true;
        const std::uintptr_t super = *reinterpret_cast<const std::uintptr_t*>(ci + g->player.super);
        if (super == ci) break;
        ci = super;
    }
    return false;
}

// Looks for the character's animatable; true with where it is. A fault reading the character ends the look.
bool FindAnimatable(std::uintptr_t character, std::uint32_t& offset, bool& pointed) {
    for (std::uint32_t off = 0; off < kAnimatableReach; off += 8) {
        __try {
            if (IsAnimatable(character + off)) {
                offset = off;
                pointed = false;
                return true;
            }
        } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
            return false;
        }
        __try {
            const std::uintptr_t p = CU_SEH_LOAD(reinterpret_cast<const std::uintptr_t*>(character + off));
            if (p && (p & 7) == 0 && IsAnimatable(p)) {
                offset = off;
                pointed = true;
                return true;
            }
        } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        }
    }
    return false;
}

// The local player's character, by the game's own lookups (discover.h Player). The reads are guarded and the
// game's two lookups are not: each is called only on an object that reads (the player manager, the moved
// player), so a pointer the game is letting go of reads as a fault here instead of inside its code.
Read FindPlayer(std::uintptr_t& player) {
    using cameraunlock::memory::SafeRead;
    std::uintptr_t context = 0, manager = 0;
    if (!SafeRead(g->module + g->player.context, context)) return Read::Fault;
    if (!context) return Read::NoContext;
    if (!SafeRead(context + g->player.players, manager)) return Read::Fault;
    if (!manager) return Read::NoManager;
    if (!cameraunlock::memory::RangeReadable(manager, sizeof(std::uintptr_t))) return Read::Fault;
    player = reinterpret_cast<FindPlayerFn>(g->module + g->player.findPlayer)(manager, 0);
    return player ? Read::Ok : Read::NoPlayer;
}

Read FindCharacter(std::uintptr_t& character) {
    using cameraunlock::memory::SafeRead;
    std::uintptr_t player = 0;
    if (const Read read = FindPlayer(player); read != Read::Ok) return read;
    std::uint32_t add = 0, sub = 0;
    if (!SafeRead(g->module + g->player.shiftAdd, add) || !SafeRead(g->module + g->player.shiftSub, sub)) return Read::Fault;
    const std::uintptr_t moved = player + std::uint64_t{add} - std::uint64_t{sub};
    if (!cameraunlock::memory::RangeReadable(moved, sizeof(std::uintptr_t))) return Read::Fault;
    character = reinterpret_cast<CharacterFn>(g->module + g->player.character)(moved);
    return character ? Read::Ok : Read::NoCharacter;
}

// IsAnimatable with its reads guarded: false in `faulted` when one faulted.
bool AnimatableGuarded(std::uintptr_t object, bool& faulted) {
    faulted = false;
    __try {
        return IsAnimatable(object);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        faulted = true;
        return false;
    }
}

std::uintptr_t AnimatableOf(std::uintptr_t character) {
    if (!g->animatablePointed) return character + g->animatableOffset;
    std::uintptr_t p = 0;
    return cameraunlock::memory::SafeRead(character + g->animatableOffset, p) ? p : 0;
}

}  // namespace

void Install(std::uintptr_t module, std::size_t size, const found::Player& player) {
    g = new State();
    g->module = module;
    g->end = module + size;
    g->player = player;
}

bool Installed() { return g != nullptr; }

namespace {

const char* Why(Read read) {
    switch (read) {
        case Read::Ok: return nullptr;
        case Read::NoContext: return "the game has no client context";
        case Read::NoManager: return "the game has no player manager";
        case Read::NoPlayer: return "there is no first player";
        case Read::NoCharacter: return "the first player has no character";
        case Read::Fault: return "reading the first player's character faulted";
    }
    throw std::logic_error("the character lookup answered in a way the backend does not know");
}

}  // namespace

const char* Find(std::uintptr_t& player) { return Why(FindPlayer(player)); }

const char* Character(std::uintptr_t& character) { return Why(FindCharacter(character)); }

const char* Bones(std::uintptr_t& bones) {
    std::uintptr_t character = 0;
    if (const char* why = Character(character)) return why;
    const double now = uht::NowMs();
    if (character != g->character) {
        g->character = character;
        g->haveAnimatable = false;
        g->saidMissing = false;
        g->scannedMs = now - kRescanMs;
    }
    if (!g->haveAnimatable && now - g->scannedMs >= kRescanMs) {
        g->scannedMs = now;
        g->haveAnimatable = FindAnimatable(character, g->animatableOffset, g->animatablePointed);
        if (g->haveAnimatable)
            log::Line("player: the player's character %p holds its animatable %s +0x%X", reinterpret_cast<void*>(character),
                      g->animatablePointed ? "by a pointer at" : "at", g->animatableOffset);
        else if (!g->saidMissing) {
            g->saidMissing = true;
            log::Line("player: no animatable within 0x%X bytes of the player's character %p yet; looked for again each second", kAnimatableReach,
                      reinterpret_cast<void*>(character));
        }
    }
    if (!g->haveAnimatable) return "the player's character holds no animatable the backend can find";
    const std::uintptr_t animatable = AnimatableOf(character);
    if (!animatable) return "the player's character has no animatable";
    bool faulted = false;
    if (!AnimatableGuarded(animatable, faulted)) return faulted ? "reading the player's animatable faulted" : "the player's animatable is not one";
    bones = animatable + g->player.boneBase;
    return cameraunlock::memory::RangeReadable(bones, sizeof(std::uintptr_t)) ? nullptr : "reading the player's animatable faulted";
}

const char* HeadBone(std::uintptr_t bones, float* out) {
    return reinterpret_cast<BoneFn>(g->module + g->player.bone)(bones, found::kHeadBoneHash, out, false) ? nullptr
                                                                                                         : "the player's animatable has no head bone";
}

}  // namespace uht::frostbite::player
