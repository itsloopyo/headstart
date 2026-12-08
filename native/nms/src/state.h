// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/safe_memory.h>

#include "discovery.h"

// The game's own state, read where discovery found it, for the gates and the
// crosshair. Every read goes through a guarded copy: the globals block and
// what it points at are the engine's, and a read that faults reads nothing.
namespace uht::nms::state {

template <class T>
std::optional<T> Read(std::uintptr_t at) {
    T v{};
    if (!at || !cameraunlock::memory::SafeRead(at, v)) return std::nullopt;
    return v;
}

// Takes what discovery found. in_play reads the state machine's slot
// discovery found (each state is a static object of the image whose first
// qword is its vtable); without the slot or the states it does not read.
void Install(const Resolved& r, std::uintptr_t moduleBase);

// The block every gate reads from, or 0 when its pointer does not read.
std::uintptr_t Globals();

// The values a profile's gates name (profile.h kValues), or nothing when the
// value does not read on this build or right now.
std::optional<double> Value(const std::string& name);

// Whether the explorer is flying a ship, by the game's own getter; nothing when
// discovery found none or it does not read.
std::optional<bool> InShip();

// The up the explorer walks on, in the game's world frame and of unit length,
// where they have one: whenever the ship getter names no ship and the
// character is not dead, in a full-body animation or on a spacewalk. There
// is none in a ship or in those four states
// (no-mans-sky-headtracking src/core/game_state.cpp:522-554 GetWalkingUp), and
// none where discovery found no walking up or it does not read. `why` says
// which, a fixed string, for a log line when it changes.
struct Walking {
    bool have = false;
    float up[3] = {};
    const char* why = "";
};
Walking WalkingUp();

// The engine's render size, width over height, from the graphics manager its
// own projection divides by (Install only when discovery found it); nothing
// when it does not read.
std::optional<double> Aspect();

// What the state machine scan found, for the log.
std::string Describe();

}  // namespace uht::nms::state
