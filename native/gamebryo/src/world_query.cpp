// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "world_query.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <cameraunlock/logging/file_log.h>

#include "live.h"

namespace uht::gamebryo {

namespace log = cameraunlock::logging;

namespace {

constexpr std::size_t kQueryBytes = 512;

}  // namespace

WorldHit TraceWorld(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float distance,
                    bool cameraCollision) {
    const Addresses& a = live::A();
    const Layout& l = live::L();
    auto* world = *reinterpret_cast<void**>(a.tesWorld);
    std::uint8_t* player = live::Player();
    if (!live::Object(world, 4, 0, "TES world trace receiver") || !player) return {};
    auto* process = *reinterpret_cast<std::uint8_t**>(player + l.playerProcess);
    if (!live::Object(process, l.processController + 4, live::B().processVtable, "HighProcess collision controller"))
        return {};
    auto* controller = *reinterpret_cast<std::uint8_t**>(process + l.processController);
    if (!live::Object(controller, l.controllerPhantom + 4, 0, "character controller")) return {};
    auto* phantom = *reinterpret_cast<std::uint8_t**>(controller + l.controllerPhantom);
    if (!live::Object(phantom, l.phantomObject + 4, 0, "character phantom")) return {};
    auto* object = *reinterpret_cast<std::uint8_t**>(phantom + l.phantomObject);
    if (!live::Object(object, l.objectFilter + 4, 0, "collision filter owner")) return {};

    alignas(16) std::uint8_t query[kQueryBytes]{};
    const std::uint32_t group = *reinterpret_cast<std::uint32_t*>(object + l.objectFilter) & l.collisionGroupMask;
    const std::uint32_t filter = group | (cameraCollision ? l.layerCamera : l.layerAim);
    const std::uint32_t missingKey = UINT32_MAX;
    float fraction = 1.0f;
    std::memcpy(query + l.rayFilter, &filter, sizeof(filter));
    std::memcpy(query + l.rayFraction, &fraction, sizeof(fraction));
    std::memcpy(query + l.rayShapeKey, &missingKey, sizeof(missingKey));
    std::memcpy(query + l.rayRootShapeKey, &missingKey, sizeof(missingKey));
    const auto ray = CastDirection(direction);
    const auto end = start + ray * distance;
    const float from[4] = {start.x * l.worldToHavok, start.y * l.worldToHavok, start.z * l.worldToHavok, 0};
    const float to[4] = {end.x * l.worldToHavok, end.y * l.worldToHavok, end.z * l.worldToHavok, 0};
    std::memcpy(query + l.rayStart, from, sizeof(from));
    std::memcpy(query + l.rayEnd, to, sizeof(to));
    if (a.castRayTakesFlag) {
        using CastRay = void*(__thiscall*)(void*, void*, bool);
        reinterpret_cast<CastRay>(a.castRay)(world, query, true);
    } else {
        using CastRay = void*(__thiscall*)(void*, void*);
        reinterpret_cast<CastRay>(a.castRay)(world, query);
    }
    std::memcpy(&fraction, query + l.rayFraction, sizeof(fraction));
    // A finite fraction below 0 is a hit behind the start, which says nothing
    // about what lies ahead: the query goes unanswered (the lean holds, the
    // reticle is not re-projected this frame), logged once for each kind.
    if (std::isfinite(fraction) && fraction < 0.0f) {
        static bool logged[2] = {false, false};
        if (!logged[cameraCollision ? 1 : 0]) {
            logged[cameraCollision ? 1 : 0] = true;
            log::Line("world: a %s trace from %.1f %.1f %.1f along %g %g %g hit before its start (fraction %g); "
                      "such a trace goes unanswered (logged once)",
                      cameraCollision ? "lean" : "aim", start.x, start.y, start.z, ray.x, ray.y, ray.z, fraction);
        }
        return {};
    }
    if (!std::isfinite(fraction) || fraction > 1.0f) {
        char why[512];
        std::uint32_t bits = 0;
        std::memcpy(&bits, &fraction, sizeof(bits));
        std::snprintf(why, sizeof(why),
                      "the world trace returned a fraction outside 0 to 1 (%g, 0x%08X) for a %s trace of %g units "
                      "from %g %g %g along %g %g %g; the player's filter 0x%08X, query filter 0x%08X",
                      fraction, bits, cameraCollision ? "lean" : "aim", distance, start.x, start.y, start.z, ray.x,
                      ray.y, ray.z, *reinterpret_cast<std::uint32_t*>(object + l.objectFilter), filter);
        live::Reject(why);
        return {};
    }
    return {true, fraction < 1.0f, distance * fraction};
}

}  // namespace uht::gamebryo
