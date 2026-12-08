// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "sights.h"

#include <Windows.h>

#include <atomic>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/memory/safe_memory.h>

#include "vtable.h"

namespace uht::dawn::sights {
namespace {

// The slots of the two stances that lead to the character (discover.h Sights): two each in v1.19.
constexpr int kMaxHooks = 8;

struct State {
    found::Sights s;
    std::uintptr_t ironSight = 0, goingToIronSight = 0, player = 0;
    vtable::SlotFn originals[kMaxHooks] = {};
    std::atomic<std::uintptr_t> stance{0}, character{0};
    std::atomic<unsigned long long> others{0}, unread{0};
};
State* g = nullptr;

// The character `stance` leads to, 0 when the chain does not read.
std::uintptr_t CharacterOf(std::uintptr_t stance) {
    std::uintptr_t context = 0, data = 0, character = 0;
    if (!cameraunlock::memory::SafeRead(stance + static_cast<std::intptr_t>(g->s.context), context) || !context) return 0;
    if (!cameraunlock::memory::SafeRead(context + static_cast<std::intptr_t>(g->s.data), data) || !data) return 0;
    if (!cameraunlock::memory::SafeRead(data + static_cast<std::intptr_t>(g->s.character), character)) return 0;
    return character;
}

bool IsPlayer(std::uintptr_t character) {
    std::uintptr_t vtable = 0;
    return character && cameraunlock::memory::SafeRead(character, vtable) && vtable == g->player;
}

void Note(std::uintptr_t stance) {
    const std::uintptr_t character = CharacterOf(stance);
    std::uintptr_t vtable = 0;
    if (!character || !cameraunlock::memory::SafeRead(character, vtable)) {
        g->unread.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (vtable != g->player) {
        g->others.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g->stance.store(stance, std::memory_order_release);
    g->character.store(character, std::memory_order_release);
}

// The original goes first and Note after, so its arguments reach it as the
// game passed them: GoingToIronSight's per-frame update (slot 9 in v1.19)
// takes the frame's time in xmm1, which the built hook touches nowhere before
// the call (read in the exe's code, 2026-11-12).
template <int I>
std::uintptr_t Hook(std::uintptr_t stance, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e) {
    const std::uintptr_t r = g->originals[I](stance, a, b, c, d, e);
    Note(stance);
    return r;
}

template <int... Is>
vtable::SlotFn HookAt(int i, std::integer_sequence<int, Is...>) {
    const vtable::SlotFn hooks[] = {&Hook<Is>...};
    return hooks[i];
}

}  // namespace

void Install(std::uintptr_t moduleBase, const found::Sights& sights) {
    if (sights.slots.size() > static_cast<std::size_t>(kMaxHooks))
        throw std::runtime_error("the sights' stances have " + std::to_string(sights.slots.size()) + " slots that lead to the character, more than the " +
                                 std::to_string(kMaxHooks) + " the backend hooks");
    g = new State();
    g->s = sights;
    g->ironSight = moduleBase + sights.ironSight;
    g->goingToIronSight = moduleBase + sights.goingToIronSight;
    g->player = moduleBase + sights.player;
    for (std::size_t i = 0; i < sights.slots.size(); ++i) {
        const auto& [vtable, slot] = sights.slots[i];
        const char* what = vtable == sights.ironSight ? "a slot of the iron sight stance" : "a slot of the stance raising the sights";
        vtable::Patch(moduleBase, vtable, slot, HookAt(static_cast<int>(i), std::make_integer_sequence<int, kMaxHooks>{}), g->originals[i],
                              what);
    }
}

bool Up() {
    const std::uintptr_t stance = g->stance.load(std::memory_order_acquire);
    if (!stance) return false;
    std::uintptr_t vtable = 0;
    if (!cameraunlock::memory::SafeRead(stance, vtable) || (vtable != g->ironSight && vtable != g->goingToIronSight)) return false;
    const std::uintptr_t character = CharacterOf(stance);
    return character == g->character.load(std::memory_order_acquire) && IsPlayer(character);
}

void Forget() {
    g->stance.store(0, std::memory_order_release);
    g->character.store(0, std::memory_order_release);
}

unsigned long long OthersSeen() { return g->others.load(std::memory_order_relaxed); }

unsigned long long UnreadSeen() { return g->unread.load(std::memory_order_relaxed); }

}  // namespace uht::dawn::sights
