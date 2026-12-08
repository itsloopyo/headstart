// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>

#include "discovery.h"

// Which entities a trace hits, as the game's own UTIL_TraceLine decides with
// the local player to ignore and COLLISION_GROUP_NONE (the per-game mods'
// traces: black-mesa-headtracking src/lean_trace.cpp:92 and
// src/aim_point.cpp:85, half-life-2-headtracking src/aim_point.cpp:100,
// portal-headtracking src/aim_point.cpp:102). Its CTraceFilterSimple passes
// through the player and what the player owns (its grenades, bolts, rockets
// and charges), debris unless the mask has CONTENTS_DEBRIS, and the
// collision groups the game rules let nothing collide with: a player in a
// vehicle and the invisible door blockers.
namespace uht::source {

inline constexpr unsigned kContentsDebris = 0x4000000;
inline constexpr std::int32_t kGroupDebris = 1, kGroupInVehicle = 10, kGroupDoorBlocker = 14;

// The local player a trace passes through; player null for a trace that hits
// the world and static props only.
struct EntityPass {
    const void* player = nullptr;
    std::uint32_t playerHandle = 0;  // its CBaseHandle, which an entity it owns holds in m_hOwnerEntity
};

// Where C_BaseEntity keeps the networked m_hOwnerEntity and m_CollisionGroup
// (DT_BaseEntity), from the start of the entity.
struct EntityFields {
    std::uint32_t owner = 0;
    std::uint32_t collisionGroup = 0;
};

// The handle GetRefEHandle returns for `entity`, through the slot the static
// prop test was read from.
inline std::uint32_t RefHandle(const void* entity, const StaticPropTest& props) {
    using GetRefEHandle = const std::uint32_t*(__thiscall*)(const void*);
    const auto method = (*static_cast<void* const* const*>(entity))[props.refHandleSlot];
    return *reinterpret_cast<GetRefEHandle>(method)(entity);
}

// Whether a trace with `mask` stops at `entity`, an IHandleEntity the engine
// hands the filter (null for the world). With no player in `pass` only the
// world and static props are hit. A static prop is not a C_BaseEntity, so its
// fields are never read; every other entity in the client's solid list is one.
inline bool HitsEntity(const void* entity, unsigned mask, const StaticPropTest& props, const EntityFields& fields, const EntityPass& pass) {
    if (!entity) return true;
    if (props.refHandleSlot < 0) return false;
    if ((RefHandle(entity, props) & props.mask) == props.value) return true;
    if (!pass.player || entity == pass.player) return false;
    const auto* const base = static_cast<const std::uint8_t*>(entity);
    std::uint32_t owner;
    std::memcpy(&owner, base + fields.owner, sizeof(owner));
    if (owner == pass.playerHandle) return false;
    std::int32_t group;
    std::memcpy(&group, base + fields.collisionGroup, sizeof(group));
    if (group == kGroupDebris) return (mask & kContentsDebris) != 0;
    return group != kGroupInVehicle && group != kGroupDoorBlocker;
}

}  // namespace uht::source
