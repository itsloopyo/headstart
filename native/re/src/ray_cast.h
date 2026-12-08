// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <cameraunlock/math/vec3.h>
#include <cameraunlock/re_engine/tdb.h>

#include "rt/rt.h"

// The engine's ray cast, as the aim trace and the lean trace both make it:
// castRay(query, result) into a result made by the caller, after clearOptions,
// the form REFramework's synchronous casts use in Resident Evil 2 and Village.
// Resident Evil 4 aborts the process (a fast fail, which no handler sees)
// inside the one-argument castRay(query).
namespace uht::re {

struct RayCast {
    // Finds the cast's methods and checks the layouts it hands the engine.
    // Throws naming what is missing, after `who`, the feature casting.
    explicit RayCast(const std::string& who);

    // Room for the via.physics.ContactPoint getContactPoint writes back.
    static constexpr std::size_t kContactBytes = sizeof(float) * 64;

    // Points `query` from `from` to `to`, in the engine's metres, to report
    // every hit, nearest first. A call can fault; the caller guards it.
    void Aim(void* ctx, void* query, const float* from, const float* to) const {
        setRay(ctx, query, from, to);
        clearOptions(ctx, query);
        enableAllHits(ctx, query);
        enableNearSort(ctx, query);
    }

    using SetRay = void (*)(void* ctx, void* self, const float* from, const float* to);
    using Call = void (*)(void* ctx, void* self);
    using CastInto = void (*)(void* ctx, void* query, void* result);
    using Count = std::uint32_t (*)(void* ctx, void* self);
    using Contact = void* (*)(void* out, void* ctx, void* self, std::uint32_t index);

    const rt::Type* queryType = nullptr;
    const rt::Type* resultType = nullptr;
    const rt::Type* contactType = nullptr;
    SetRay setRay = nullptr;
    Call clearOptions = nullptr, enableAllHits = nullptr, enableNearSort = nullptr;
    CastInto cast = nullptr;
    Count numContactPoints = nullptr;
    Contact getContactPoint = nullptr;
};

// A vector of the shared frame as the engine's, times `scale`: (y, z, -x), with
// 0.01 taking centimetres to metres.
inline void ToEngineVector(const cameraunlock::math::Vec3& v, float scale, float out[4]) {
    out[0] = v.y * scale, out[1] = v.z * scale, out[2] = -v.x * scale, out[3] = 0.f;
}

}  // namespace uht::re
