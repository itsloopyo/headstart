// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ray.h"

#include <cstring>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::frostbite::ray {
namespace {

using cameraunlock::memory::SafeRead;

// The game's caster: its table, a 0 and the query manager.
struct Caster {
    std::uintptr_t table = 0;
    std::uint64_t zero = 0;
    std::uintptr_t manager = 0;
};
static_assert(sizeof(Caster) == 0x18);

using CastFn = bool(__fastcall*)(const Caster* caster, const char* name, int, const float* from, const float* to, void* hit, std::uint32_t flags,
                                 const void* exclusions);

// More than the game's cast writes of a hit.
constexpr std::size_t kHitBytes = 0x80;
static_assert(found::kHitFraction + sizeof(float) <= kHitBytes && found::kHitNormal + 3 * sizeof(float) <= kHitBytes);

std::uintptr_t g_module = 0;
found::Caster g_caster;
CastFn g_cast = nullptr;
bool g_resting = false;

// The physics scene the cast would look in. 0 for an index that has none.
using SceneFn = std::uintptr_t(__fastcall*)(std::int32_t index);

}  // namespace

void Install(std::uintptr_t module, const found::Caster& caster) {
    g_module = module;
    g_caster = caster;
    g_cast = *reinterpret_cast<const CastFn*>(module + caster.table + found::kCastSlot * sizeof(void*));
    ::cameraunlock::logging::Line("ray: lines are cast by the game's own line cast (+%s)",
                                  found::Hex(reinterpret_cast<std::uintptr_t>(g_cast) - module).c_str());
}

bool Installed() { return g_cast != nullptr; }

void Rest(bool resting) { g_resting = resting; }
bool Resting() { return g_resting; }

Hit Cast(const V3& from, const V3& to) {
    Hit out;
    std::uintptr_t world = 0;
    Caster caster;
    caster.table = g_module + g_caster.table;
    // The client's world is the first.
    if (!SafeRead(g_module + g_caster.worlds, world) || !world || !SafeRead(world + g_caster.manager, caster.manager) || !caster.manager) return out;
    std::int32_t index = 0;
    if (!SafeRead(caster.manager + g_caster.sceneIndex, index) || index < 0 || !reinterpret_cast<SceneFn>(g_module + g_caster.scene)(index)) return out;
    alignas(16) const float a[4] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z), 0};
    alignas(16) const float b[4] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z), 0};
    alignas(16) std::uint8_t hit[kHitBytes] = {};
    out.cast = true;
    if (!g_cast(&caster, "HeadStart", 1, a, b, hit, found::kCastPassesPlayer, nullptr)) return out;
    float along, normal[3];
    std::memcpy(&along, hit + found::kHitFraction, sizeof along);
    std::memcpy(normal, hit + found::kHitNormal, sizeof normal);
    out.hit = true;
    out.along = along;
    out.normal = {normal[0], normal[1], normal[2]};
    return out;
}

}  // namespace uht::frostbite::ray
