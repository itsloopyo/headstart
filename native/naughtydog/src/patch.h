// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>

// The entry of the function that places the HUD's reticle on its canvas,
// patched by hand rather than through MinHook. It is prepared first, which can
// fail without touching the game, then swapped in with one aligned 8-byte
// store, since the game's jobs may be running the code. The job's call to the
// render camera's copy is redirected with core's code_patch.
namespace uht::nd::patch {

// MinHook cannot hook where the HUD places the reticle: it decodes the instruction after the first, a VEX move its
// decoder does not know. The function starts by comparing a byte at a RIP-relative address with an immediate, seven
// bytes in an aligned quadword; those seven become a jump to the detour, swapped in one store, and the trampoline
// runs the comparison from its own place before going on.
struct EntryPatch {
    std::uint8_t* entry = nullptr;
    void* trampoline = nullptr;
    LONG64 original = 0, patched = 0;
    mutable bool applied = false;
};

EntryPatch PrepareEntryPatch(std::uintptr_t entry, void* detour);

enum class Swap { In, Back };
// Puts the jump in, or the original bytes back.
void SwapEntry(const EntryPatch& e, Swap way);

}  // namespace uht::nd::patch
