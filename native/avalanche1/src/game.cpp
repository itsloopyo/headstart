// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <cmath>

namespace uht::avalanche1::game {
namespace {

std::uintptr_t g_base = 0;

}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

std::uintptr_t Character(const found::Player& player) {
    const std::uintptr_t game = Read<std::uintptr_t>(At(player.game)).value_or(0);
    const std::uintptr_t p = game ? Read<std::uintptr_t>(game + player.player).value_or(0) : 0;
    return p ? Read<std::uintptr_t>(p + player.character).value_or(0) : 0;
}

std::optional<::uht::vec::V3> HeadWorld(const found::Head& head, std::uintptr_t character) {
    const std::uintptr_t bone = Read<std::uintptr_t>(character + head.model + head.head).value_or(0);
    float at[3], world[16];
    if (!bone || !cameraunlock::memory::SafeCopy(at, bone + 0x30, sizeof at) ||
        !cameraunlock::memory::SafeCopy(world, character + head.world, sizeof world))
        return std::nullopt;
    const ::uht::vec::V3 p{at[0] * world[0] + at[1] * world[4] + at[2] * world[8] + world[12],
                           at[0] * world[1] + at[1] * world[5] + at[2] * world[9] + world[13],
                           at[0] * world[2] + at[1] * world[6] + at[2] * world[10] + world[14]};
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return std::nullopt;
    return p;
}

}  // namespace uht::avalanche1::game
