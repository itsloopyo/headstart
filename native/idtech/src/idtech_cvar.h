// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "idtech_profile.h"
#include <cameraunlock/memory/memory_view.h>

// id Tech 4's console variables, read from the static idCVar a module
// declares each one with. The 32-bit layout is what brink gamex86.dll's idCVar
// constructor (RVA 0x5820) writes: the name +4, the default +8, the
// description +0xc, the flags +0x10 with CVAR_STATIC (0x1000) set, then
// valueMin, valueMax, valueStrings, valueCompletion, integerValue +0x24,
// floatValue +0x28, and internalVar +0x2c pointed at the object itself. The
// game reads a cvar's value through internalVar, as [[object+0x2c]+0x24]
// (gamex86.dll RVA 0x357123, si_playMode), since the cvar system repoints it
// at the variable it keeps. The 64-bit layout is not read.
namespace uht::idtech::cvar {

inline constexpr std::uintptr_t kName = 0x4;
inline constexpr std::uintptr_t kFlags = 0x10;
inline constexpr std::uintptr_t kInteger = 0x24;
inline constexpr std::uintptr_t kInternal = 0x2c;
inline constexpr std::uint32_t kStatic = 0x1000;

// A static idCVar: the object and the name string it points at.
struct Found {
    std::uintptr_t object = 0;
    std::uintptr_t name = 0;
};

// The one static idCVar in `map` named `name`: a word in the module's writable
// data that points at the name in its constant data, four bytes into an object
// with CVAR_STATIC set whose internalVar names the same cvar. Nothing when the
// module holds none; throws when it holds more than one, which no id Tech 4
// module does.
std::optional<Found> Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name);

// Whether the object still holds the name it was found by; false once the
// module was unloaded or another one was loaded where it was.
bool Holds(const cameraunlock::memory::Memory& mem, const Found& at);

// The cvar's value as an integer; nothing when the object no longer holds its
// name, does not read, or is not registered yet. Until the cvar system
// registers it, internalVar is the object itself and its value is the
// constructor's 0, not the cvar's, so it is not read.
std::optional<std::int32_t> Integer(const cameraunlock::memory::Memory& mem, const Found& at);

// Why one of `gates` holds the pose off, with the value that does it; empty
// when none does. `read` gives a cvar's value by name, nothing when it does
// not read, which holds the pose off unless the gate says otherwise.
std::string HeldBy(const std::vector<uht::profile::BasicGate<profile::Path>>& gates,
                   const std::function<std::optional<std::int32_t>(const std::string&)>& read);

}  // namespace uht::idtech::cvar
