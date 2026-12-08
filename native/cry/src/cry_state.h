// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "cry_discovery.h"
#include "cry_profile.h"
#include "cry_value.h"
#include <cameraunlock/memory/memory_view.h>

// The profile's [[gate]] and [ads] values, read on the thread that runs
// ISystem::Render (the game's main thread), where the calls a value makes are
// safe to make.
namespace uht::crystate {

// `values` are the chains discovery found and `missing` why the others were
// not. A value's calls may lead into `module`'s code or any of `otherCode`.
// A value discovery did not find never reads, so a gate on it holds by
// its unreadable rule; [ads] stands aside when one of its values is missing.
// `multiplayer` is the address of gEnv->bMultiplayer, or 0 when discovery did
// not find it; `multiplayerEnv` the same flag read through a gEnv pointer,
// when that is how discovery found it. With neither, that value does not
// read, and the gate's unreadable rule holds.
void Install(std::uintptr_t moduleBase, const cameraunlock::memory::ModuleMap& module, const cry::profile::Profile& profile,
             const std::map<std::string, cry::value::Chain>& values, const std::map<std::string, std::string>& missing,
             std::uintptr_t multiplayer, const std::optional<cry::EnvField>& multiplayerEnv,
             const std::vector<cameraunlock::memory::ModuleMap>& otherCode = {});

// Why a gate holds the pose off, or empty.
std::string HeldBy();

// Whether the profile's [ads] has every value it reads.
bool AdsReady();

// Whether any [ads] aiming value reads truthy.
bool Aiming();

}  // namespace uht::crystate
