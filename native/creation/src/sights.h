// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_discovery.h"

// The [ads] aiming test as found in the game's code, read every frame. A read
// that fails is "not aiming".
namespace uht::creation::sights {

struct Test {
    // Fallout 4: the player's Actor dword holding the gun state and where in
    // it the field sits (creation_code.h FindGunState); 0 for none.
    std::uint64_t gunStateAt = 0;
    int gunStateShift = 0;
    std::uint32_t gunStateMask = 0;
    // Starfield: the global holding the player, two pointers from it and the
    // iron sights dword (creation_code.h FindSightsChain); global 0 for none.
    std::uintptr_t global = 0;
    std::uint64_t first = 0;
    std::uint64_t second = 0;
    std::uint64_t flag = 0;

    bool Known() const { return gunStateAt != 0 || global != 0; }
};

// Sighted (6) or firing with the sights up (8), the two Fallout 4's
// FirstPersonState::Update picks the iron-sights camera for
// (fallout-4-headtracking src/hooks/ads_lean.cpp IsAiming).
inline bool GunStateSighted(std::uint32_t word, int shift, std::uint32_t mask) {
    const std::uint32_t gun = (word >> shift) & mask;
    return gun == 6 || gun == 8;
}

// `player` is the PlayerCharacter the gun state is read from, 0 while there is none.
inline bool Up(const cameraunlock::memory::Memory& mem, const Test& t, std::uintptr_t player) {
    if (t.gunStateAt) {
        std::uint32_t word = 0;
        return player && mem.Get(player + t.gunStateAt, word) && GunStateSighted(word, t.gunStateShift, t.gunStateMask);
    }
    if (!t.global) return false;
    const std::uintptr_t who = mem.Ptr(t.global);
    const std::uintptr_t process = cameraunlock::memory::PlausiblePtr(who) ? mem.Ptr(who + t.first) : 0;
    const std::uintptr_t high = cameraunlock::memory::PlausiblePtr(process) ? mem.Ptr(process + t.second) : 0;
    std::uint32_t flag = 0;
    return cameraunlock::memory::PlausiblePtr(high) && mem.Get(high + t.flag, flag) && flag != 0;
}

}  // namespace uht::creation::sights
