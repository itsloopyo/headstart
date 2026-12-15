// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_state.h"

#include <cameraunlock/memory/safe_memory.h>

#include "player.h"

namespace uht::frostbite::game_state {
namespace {

using cameraunlock::memory::SafeRead;

using FindPartFn = std::uintptr_t(__fastcall*)(std::uintptr_t entity, const void* classInfo);
using AliveFn = bool(__fastcall*)(std::uintptr_t health);
using RestrictedFn = bool(__fastcall*)(std::uintptr_t player, std::int32_t action);

struct State {
    std::uintptr_t module = 0, end = 0;
    std::optional<found::Alive> alive;
    std::optional<found::Inputs> inputs;
};
State* g = nullptr;

bool InImage(std::uintptr_t p) { return p >= g->module && p < g->end; }

// True too for a character the game keeps no health for, as while it is made or let go of. The game's two functions
// check nothing, so all they read first is read here, guarded.
bool Alive(std::uintptr_t character) {
    std::uintptr_t parts = 0;
    std::uint8_t count = 0;
    if (!SafeRead(character + g->alive->parts, parts) || !parts || !SafeRead(parts + found::kPartCount, count)) return true;
    if (!cameraunlock::memory::RangeReadable(parts, found::kParts + std::size_t{count} * found::kPartBytes)) return true;
    const std::uintptr_t health =
        reinterpret_cast<FindPartFn>(g->module + g->alive->find)(character, reinterpret_cast<const void*>(g->module + g->alive->health));
    std::uintptr_t table = 0, check = 0;
    if (!health || !SafeRead(health, table) || !InImage(table) || !SafeRead(table + g->alive->slot, check) || !InImage(check)) return true;
    return reinterpret_cast<AliveFn>(check)(health);
}

// The game leaves the look alone in a scene the player may look round in, such as the Kellion's bridge at the start, and
// takes walking and the rest (rig run i2, 2026-12-15).
bool LookTaken(std::uintptr_t player) {
    const auto restricted = reinterpret_cast<RestrictedFn>(g->module + g->inputs->restricted);
    return restricted(player, found::InputAction("EIAYaw")) && restricted(player, found::InputAction("EIAPitch"));
}

}  // namespace

void Install(std::uintptr_t module, std::size_t size, const std::optional<found::Alive>& alive, const std::optional<found::Inputs>& inputs) {
    g = new State{module, module + size, alive, inputs};
}

Playing Now() {
    if (!g) return Playing::Yes;
    std::uintptr_t player = 0, character = 0;
    if (player::Find(player) || player::Character(character)) return Playing::NoCharacter;
    if (g->alive && !Alive(character)) return Playing::Dead;
    if (g->inputs && LookTaken(player)) return Playing::Cutscene;
    return Playing::Yes;
}

}  // namespace uht::frostbite::game_state
