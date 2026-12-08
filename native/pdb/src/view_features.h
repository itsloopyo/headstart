// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "detour.h"
#include "profile.h"
#include "symbols.h"

// The features hooked beside the view, each drawn from the pose the view hook
// left in State::pose. Each Bind fills its part of State from the profile,
// says what it bound in `notes`, and hands back what to detour; Install
// detours each to its hook.
namespace uht::pdb::view {

// [reticle]: the game's crosshair drawn where the clean aim lands.
detour::Target BindReticle(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes);
std::uint64_t ReticleHook(int slot, std::uint64_t* args);

// [[reticle_follow]]: what the game draws around its crosshair, moved with it.
// One target per entry, in order, and one per function named in their
// unless_inside, each once, in the order first named.
struct ReticleFollowTargets {
    std::vector<detour::Target> follows, insides;
};
ReticleFollowTargets BindReticleFollows(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes);
std::uint64_t ReticleFollowHook(int slot, std::uint64_t* args);
std::uint64_t InsideHook(int slot, std::uint64_t* args);

// [[follow]]: lights the head carries, one target per light, in order.
std::vector<detour::Target> BindFollows(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes);
std::uint64_t FollowHook(int slot, std::uint64_t* args);

double DegreesBetween(const ::cameraunlock::unreal::FVector& a, const ::cameraunlock::unreal::FVector& b);

// [weapon]: the held weapon drawn from its own view, and read back through the
// clean one.
struct WeaponTargets {
    detour::Target draw, pass, tags;
};
WeaponTargets BindWeapon(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes);
std::uint64_t WeaponDrawHook(int slot, std::uint64_t* args);
std::uint64_t WeaponPassHook(int slot, std::uint64_t* args);
std::uint64_t WeaponTagsHook(int slot, std::uint64_t* args);

}  // namespace uht::pdb::view
