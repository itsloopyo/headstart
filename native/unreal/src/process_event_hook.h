// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_set>

// A detour on UObject::ProcessEvent that runs a callback after or before one
// reflected function, for engine events a backend needs to follow: the
// animation having been evaluated, for one.
namespace uht::process_event {

// Where MinHook finds no memory near ProcessEvent (Hogwarts Legacy, rig runs
// h3 to h5), the detour goes in through the vtable entries that hold it.
// AActor overrides ProcessEvent and calls the UObject one directly, not
// through a vtable, so an actor's events then never reach a callback. Only the
// vtables of objects loaded at that moment are written: a class whose first
// object is made later keeps the original and never reaches a callback.
struct ByVtables {
    // The entries that hold ProcessEvent.
    std::function<std::unordered_set<std::uintptr_t>()> entries;
    // Whether `function` is an event of an Actor class.
    std::function<bool(std::uintptr_t function)> actorEvent;
};

// Before the first CallAfter, on the thread that installs the backend.
void SetByVtables(ByVtables byVtables);

// `params` is the call's parameter block, as the function left it.
using After = void (*)(std::uintptr_t self, void* params);

// Detours ProcessEvent at `address` once; later calls only add `after` for
// `function`. Throws when the detour cannot be made, every slot is taken, or
// the detour went in through vtables and `function` is an actor's event.
void CallAfter(std::uintptr_t address, std::uintptr_t function, After after);

// Detours ProcessEvent as CallAfter does, and throws as it does, for a callback that runs before one function. Which
// function that is changes from map to map: Before names it, and 0 for none, which it is until then. `function` is one
// it will be, for telling whether its calls come by the detour.
using BeforeCall = void (*)(std::uintptr_t self, void* params);
void WatchBefore(std::uintptr_t address, std::uintptr_t function, BeforeCall before);
void Before(std::uintptr_t function);

// How many more callbacks CallAfter can take.
std::size_t FreeSlots();

}  // namespace uht::process_event
