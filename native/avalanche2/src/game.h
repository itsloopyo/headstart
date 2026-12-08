// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/hooks/vtable_slot.h>

#include <cameraunlock/memory/safe_memory.h>

#include "avalanche2_math.h"
#include "discover.h"

// The running game, read through what discovery found, from inside the
// camera's update (view.h). Reads are guarded: an object the game is letting
// go of may already be freed, and that must not take the game down.
namespace uht::avalanche2::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

// Points the vtable slot at `slot` to `detour`, keeping what it held in
// `original`, and records it in SwappedSlots. The backend leaves the game's
// code unchanged.
void SwapSlot(std::uintptr_t slot, void* detour, void** original, const std::string& what);

// Every slot SwapSlot swapped, for an install that failed part way to put back.
::cameraunlock::hooks::SlotSwaps& SwappedSlots();

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// The implementation of the character's head look-at, or 0 when the
// character holds none (or something else) there.
std::uintptr_t LookAtImpl(const found::LookAt& lookAt, std::uintptr_t character);

// The player's CCharacter (`player` as discovery found it), or 0 while there
// is none.
std::uintptr_t Character(const found::Player& player);

// The character's bone matrix in the world (rows, then the position), false
// when the character has no skeleton to ask.
bool BoneMatrix(const found::Head& head, std::uintptr_t character, float (&out)[16]);

// Where the character's bone is in the world, through the game's own bone
// matrix; nothing when the character has no skeleton to ask or the position is not finite.
std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t character);

// The game's world ray cast from `from` along the unit `direction` for
// `lengthM` metres, filtered as its third-person camera filters: the distance
// to the first hit and the surface's normal there, or nothing when it hits
// nothing. False in `asked` when there is no physics system to ask.
// Room kept for the filter the cast takes (0xA0 bytes in the Steam build).
constexpr std::size_t kFilterRoom = 0x200;
struct RayHit {
    double distanceM = 0;
    V3 normal;
};
std::optional<RayHit> RayCast(const found::Ray& ray, const V3& from, const V3& direction, double lengthM, bool& asked);

}  // namespace uht::avalanche2::game
