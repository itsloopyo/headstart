// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_lean.h"

#include <Windows.h>

#include <cmath>
#include <cstring>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "node_math.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::lean {
namespace {

namespace log = cameraunlock::logging;

// The buffer the game's init lays out, at the offsets discovery reads off
// its code (creation_code.h CellPick); Install refuses a pick whose code
// reaches past it. The command that casts it keeps it 16-aligned.
struct alignas(16) PickData {
    std::uint8_t bytes[0x100];
};
using InitFn = void* (*)(PickData*, std::uint32_t filter, const float* origin, const float* direction, float length);
using PickFn = void* (*)(void* cell, PickData*);

struct State {
    Layout layout;
    code::CellPick at;
    cameraunlock::memory::ModuleMap map;
    InitFn init = nullptr;
    PickFn pick = nullptr;
    std::uintptr_t playerGlobal = 0;
    profile::Collision collision;
    bool loggedNear = false;
    // The world the pick ran in did not read as the game's, so its reference
    // could not be given back: the pick is never called again.
    bool faulted = false;
    bool loggedNoCell = false;
    ULONGLONG reportedAt = 0;
    int reportedOutcome = -1;  // queried | blocked << 1, as last logged
    Ray lastHit{};
    float lastHitUnits = 0;
};

State* g = nullptr;
const cameraunlock::memory::ProcessMemory g_mem;

template <class T>
T& Field(PickData& d, std::size_t at) {
    return *reinterpret_cast<T*>(d.bytes + at);
}

// The game holds the world the pick ran in with a reference counted in the
// low half of a dword, tested live by a word, and lets it go through a
// vtable slot at the last; the command that casts the pick releases it so,
// and discovery reads all three off that code (creation_code.h CellPick).
// False when the world does not read as one of the game's objects (its
// vtable in the module, the release slot in its code), so it is not released.
bool ReleaseWorld(std::uintptr_t world) {
    if (!world) return true;
    std::uint16_t live = 0;
    if (!g_mem.Get(world + g->at.worldLiveAt, live)) return false;
    if (live == 0) return true;
    const std::uintptr_t vtable = g_mem.Ptr(world);
    const std::uintptr_t release = g->map.InModule(vtable) ? g_mem.Ptr(vtable + g->at.worldReleaseSlot * sizeof(std::uintptr_t)) : 0;
    if (!g->map.InCode(release) || !cameraunlock::memory::RangeWritable(world + g->at.worldCountAt, sizeof(std::uint16_t))) return false;
    if (_InterlockedDecrement16(reinterpret_cast<volatile short*>(world + g->at.worldCountAt)) == 0)
        reinterpret_cast<void (*)(void*)>(release)(reinterpret_cast<void*>(world));
    return true;
}

// Query calls this only on a cell whose vtable is in the module. The world the
// pick hands back is released only as ReleaseWorld checks; false when it could
// not be released.
bool CastChecked(void* cell, PickData& data, const float* origin, const float* direction, float length) {
    g->init(&data, g->collision.layer, origin, direction, length);
    // Neither spends the game's per-frame pick budget nor is skipped once
    // it is spent (fallout-4-headtracking src/lean_trace.cpp).
    data.bytes[g->at.budgetAt] = 0;
    data.bytes[g->at.budgetAt + 1] = 0;
    g->pick(cell, &data);
    return ReleaseWorld(Field<std::uintptr_t>(data, g->at.worldAt));
}

Ray Cast(void* cell, const float from[3], const float direction[3], float length) {
    PickData data{};
    // The init may load them as whole vectors.
    alignas(16) const float origin[4] = {from[0], from[1], from[2], 0};
    alignas(16) const float dir[4] = {direction[0], direction[1], direction[2], 0};
    if (!CastChecked(cell, data, origin, dir, length)) {
        g->faulted = true;
        log::Line("lean: the world the game's pick ran in does not read as the game's, so it is not released and leans are no longer kept "
                  "out of walls this session");
        return {};
    }
    Ray r;
    const code::CellPick& at = g->at;
    r.queried = Field<std::uintptr_t>(data, at.worldAt) != 0 && data.bytes[at.skippedAt] == 0;
    r.hit = Field<std::uint32_t>(data, at.hitAt) != 0;
    const float total = Field<float>(data, at.lengthAt);
    r.fraction = total > 0 ? Field<float>(data, at.hitDistanceAt) / total : -1.0f;
    r.cosine = dir[0] * Field<float>(data, at.normalAt) + dir[1] * Field<float>(data, at.normalAt + 4) +
               dir[2] * Field<float>(data, at.normalAt + 8);
    r.filter = Field<std::uint32_t>(data, at.hitFilterAt);
    if (r.hit && (!std::isfinite(r.fraction) || !std::isfinite(r.cosine) || r.fraction < 0 || r.fraction > 1)) r.queried = false;
    return r;
}

}  // namespace

bool Install(const Layout& layout, const code::CellPick& pick, const cameraunlock::memory::ModuleMap& map, std::uintptr_t moduleBase,
             const profile::Collision& collision) {
    if (pick.extent > sizeof(PickData)) {
        log::Line("lean: the game's pick reaches +0x%llX into its buffer, past the 0x%zX this backend gives it, so leans are not kept "
                  "out of walls",
                  static_cast<unsigned long long>(pick.extent), sizeof(PickData));
        return false;
    }
    g = new State;
    g->layout = layout;
    g->at = pick;
    g->map = map;
    g->init = reinterpret_cast<InitFn>(moduleBase + pick.init);
    g->pick = reinterpret_cast<PickFn>(moduleBase + pick.pick);
    g->playerGlobal = moduleBase + pick.player;
    g->collision = collision;
    std::string layers;
    for (std::uint32_t l : collision.blockingLayers) layers += (layers.empty() ? "" : ", ") + std::to_string(l);
    log::Line("lean: kept out of walls by the world pick at RVA 0x%X (built by RVA 0x%X) through the player's cell at +0x%llX, on "
              "layer %u, stopping at layers %s, %.1f cm off",
              pick.pick, pick.init, static_cast<unsigned long long>(pick.cellAt), collision.layer, layers.c_str(),
              collision.shared.radiusCm);
    log::Line("lean: the pick's buffer as its code lays it out: filter +0x%llX, length +0x%llX, normal +0x%llX, hit distance +0x%llX, "
              "hit filter +0x%llX, hit +0x%llX, world +0x%llX (live word +0x%llX, count +0x%llX, release slot %llu), budget +0x%llX, "
              "skipped +0x%llX, reached up to +0x%llX",
              static_cast<unsigned long long>(pick.filterAt), static_cast<unsigned long long>(pick.lengthAt),
              static_cast<unsigned long long>(pick.normalAt), static_cast<unsigned long long>(pick.hitDistanceAt),
              static_cast<unsigned long long>(pick.hitFilterAt), static_cast<unsigned long long>(pick.hitAt),
              static_cast<unsigned long long>(pick.worldAt), static_cast<unsigned long long>(pick.worldLiveAt),
              static_cast<unsigned long long>(pick.worldCountAt), static_cast<unsigned long long>(pick.worldReleaseSlot),
              static_cast<unsigned long long>(pick.budgetAt), static_cast<unsigned long long>(pick.skippedAt),
              static_cast<unsigned long long>(pick.extent));
    return true;
}

cameraunlock::camera::LeanObstruction Query(void* context, const cameraunlock::math::Vec3& start,
                                            const cameraunlock::math::Vec3& direction, float maxDistance) {
    if (!g || g->faulted) return {};
    const auto camera = reinterpret_cast<std::uintptr_t>(context);
    const double units = g->layout.unitsPerMetre / 100.0;  // per cm
    const float nearUnits = g_mem.Or0<float>(camera + g->layout.frustumNear);
    if (!std::isfinite(nearUnits) || nearUnits <= 0 || nearUnits > 1000) {
        if (!g->loggedNear) {
            g->loggedNear = true;
            log::Line("lean: the NiCamera's near plane reads %g, so this lean is not kept out of walls", nearUnits);
        }
        return {};
    }
    const std::uintptr_t player = g_mem.Ptr(g->playerGlobal);
    const std::uintptr_t cell = cameraunlock::memory::PlausiblePtr(player) ? g_mem.Ptr(player + g->at.cellAt) : 0;
    if (!cameraunlock::memory::PlausiblePtr(cell) || !g->map.InModule(g_mem.Ptr(cell))) {
        if (!g->loggedNoCell) {
            g->loggedNoCell = true;
            log::Line("lean: the player has no cell to cast in, so this lean is not kept out of walls");
        }
        return {};
    }
    g->loggedNoCell = false;
    // The eye is held off the wall by the profile's radius, and never nearer
    // than the near plane and a unit, as the fleet mod's clamp skin is.
    const float standoff = std::max(static_cast<float>(g->collision.shared.radiusCm * units), nearUnits + 1.0f);
    const float from[3] = {static_cast<float>(start.x * units), static_cast<float>(-start.y * units), static_cast<float>(start.z * units)};
    const float dir[3] = {direction.x, -direction.y, direction.z};
    Ray last{};
    float lastAt = 0;
    const auto answer = Walk(static_cast<float>(maxDistance * units), standoff, g->collision.blockingLayers, [&](float at, float length) {
        const float origin[3] = {from[0] + dir[0] * at, from[1] + dir[1] * at, from[2] + dir[2] * at};
        const Ray r = Cast(reinterpret_cast<void*>(cell), origin, dir, length);
        if (r.queried && r.hit) {
            last = r;
            lastAt = at + r.fraction * length;
        }
        return r;
    });
    if (last.hit) {
        g->lastHit = last;
        g->lastHitUnits = lastAt;
    }
    // Logged when whether the pick ran or was blocked changes, at most every 5 s,
    // not every 5 s of a lean that stays the same.
    const ULONGLONG now = GetTickCount64();
    const int outcome = (answer.queried ? 1 : 0) | (answer.blocked ? 2 : 0);
    if (outcome != g->reportedOutcome && now - g->reportedAt >= 5000) {
        g->reportedAt = now;
        g->reportedOutcome = outcome;
        log::Line("lean: pick %s, %s; last hit %.1f units out on layer %u (filter %08X), cosine %.3f; standoff %.1f units, near %.1f",
                  answer.queried ? "ran" : "did NOT run", answer.blocked ? "blocked" : "clear", g->lastHitUnits, g->lastHit.filter & 0x7F,
                  g->lastHit.filter, g->lastHit.cosine, standoff, nearUnits);
    }
    if (!answer.queried) return answer;
    return {true, answer.blocked, static_cast<float>(answer.distance / units)};
}

}  // namespace uht::creation::lean
