// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "image.h"

// What discovery tells from code it has read. The reading is per
// architecture (discovery.cpp, discovery_x64.cpp); what it means is the same
// in both.
namespace uht::source {

// Displacements from each pointer argument (numbered from the first after
// `this`) that the function reads or writes as a byte, and that it reads or
// writes as a 32-bit float (x87, SSE scalar, or a store of 1.0f's bits).
struct ArgumentReads {
    std::map<int, std::set<std::int32_t>> bytes;
    std::map<int, std::set<std::int32_t>> floats;
};

// Whether the x87 instruction `opcode` /`reg` with a memory operand writes it.
inline bool X87Stores(std::uint8_t opcode, int reg) {
    switch (opcode) {
        case 0xD9: return reg == 2 || reg == 3 || reg == 6 || reg == 7;
        case 0xDB: return (reg >= 1 && reg <= 3) || reg == 7;
        case 0xDD: return (reg >= 1 && reg <= 3) || reg == 6 || reg == 7;
        case 0xDF: return (reg >= 1 && reg <= 3) || reg == 6 || reg == 7;
        default: return false;
    }
}

// IEngineTrace::TraceRay(const Ray_t&, unsigned, ITraceFilter*, trace_t*):
// arguments 0 and 3.
inline constexpr int kTraceRayRay = 0, kTraceRayTrace = 3;

// trace_t (CGameTrace over CBaseTrace) declares fraction, contents,
// dispFlags, allsolid and startsolid in that order in every branch, and no
// bool after them: contents (4 bytes), dispFlags (2) and allsolid (1) put
// startsolid kFractionToStartSolid bytes past fraction. TraceRay tests or
// sets startsolid (and allsolid) and scales fraction, so startsolid is the
// highest byte it touches of the trace and fraction the highest float it
// touches below that. Empty with `why` when the reads do not show both, or
// show them other than that far apart.
inline constexpr std::int32_t kFractionToStartSolid = 0xB;
struct TraceLayout {
    std::uint32_t fraction = 0;
    std::uint32_t startSolid = 0;
};
std::optional<TraceLayout> TraceLayoutOf(const ArgumentReads& reads, std::string& why);

// An IVEngineClient method that returns an int it loads from a writable
// global, or from a dword field of what a call returns, and returns it as
// loaded or one more.
struct EngineGetter {
    using Source = std::tuple<Va, Va, std::int32_t>;  // global, call target, field
    Va global = 0;
    Va call = 0;
    std::int32_t field = 0;
    bool plusOne = false;
    Source Key() const { return {global, call, field}; }
};

// GetLocalPlayer is the one getter returning one more than it loads (the
// engine counts players from 0, entities from 1). GetMaxClients is the one
// returning a value as loaded from a source another of the methods compares
// a player index with (GetPlayerInfo's bound). `localPlayer` holds the slots
// of the plus-one getters, `plain` the other getters' slots by source and
// `compared` the sources a method compares a register with. Both 0 with the
// reason in `why` when either is not exactly one.
struct EngineClientGetters {
    Va getMaxClients = 0;
    Va getLocalPlayer = 0;
};
EngineClientGetters PickEngineClientGetters(const std::vector<Va>& methods, const std::vector<int>& localPlayer,
                                            const std::map<EngineGetter::Source, std::vector<int>>& plain,
                                            const std::set<EngineGetter::Source>& compared, std::string& why);

// What a register holds as ReadListMethod follows a method: `this`, its
// vtable, an entry of that vtable, or a pointer loaded from `offset` into
// anything else.
struct ListTag {
    enum Kind : std::uint8_t { Unknown, This, ThisVtable, OwnEntry, OtherEntry } kind = Unknown;
    std::int32_t offset = 0;
};

// What the entity list lookups tell from one IClientEntityList method.
// Along every path through it: `ownCalls`, the vtable byte offsets of the
// virtual calls (and tail jumps) it makes on its own `this`; `otherCalls`, of
// those it makes on anything else; `loadsIndexed`, whether it loads its
// return register from memory indexed off `this` ([this + index*scale + d]).
struct ListMethodShape {
    bool oneArgument = false;
    bool directCalls = false;
    std::set<std::int32_t> ownCalls;
    std::set<std::int32_t> otherCalls;
    bool loadsIndexed = false;
};

// IClientEntityList's GetClientNetworkable(int), GetClientNetworkableFromHandle,
// GetClientUnknownFromHandle, GetClientEntity(int) and
// GetClientEntityFromHandle, as slots of `shapes`. The two FromHandle lookups
// both call one virtual of `this` (UnknownFromHandle, which makes no call)
// and then one of what it returns, a different one each. GetClientEntity
// makes one virtual call, on what it loads by index, and it is the one the
// entity lookup by handle makes too. GetClientNetworkable makes no call and
// loads its result by index from `this`. All -1 with the reason in `why`
// when any of them is not exactly one.
struct EntityListMethods {
    int networkable = -1;
    int networkableFromHandle = -1;
    int unknownFromHandle = -1;
    int entity = -1;
    int entityFromHandle = -1;
};
EntityListMethods PickEntityListMethods(const std::vector<ListMethodShape>& shapes, std::string& why);

}  // namespace uht::source
