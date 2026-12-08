// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "kex_math.h"

// The engine's architecture raycast, the one the "PortalRaycast" script
// binding calls: the level's walls, floors and ceilings, not its objects.
namespace uht::kexdark::raycast {

struct Hit {
    bool queried = false;  // the portal service was up to ask
    bool hit = false;
    V3 at;
};

// The line from `from` to `to`. The service answers "no hit" as well when
// `from` is in no cell of the level (in its solid) or no level is loaded:
// its Raycast (cEngineSrv's vtable slot the binding calls) returns 1 with
// the hit only when the line starts in a cell and stops short of `to`.
inline Hit Cast(const found::Raycast& r, const V3& from, const V3& to) {
    Hit out;
    const std::uintptr_t service = *reinterpret_cast<const std::uintptr_t*>(r.service);
    if (!service) return out;
    using Fn = int (*)(std::uintptr_t, const float*, const float*, float*);
    const auto fn = *reinterpret_cast<const Fn*>(*reinterpret_cast<const std::uintptr_t*>(service) + r.slot);
    const float f[3] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)};
    const float t[3] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z)};
    float h[3] = {};
    out.queried = true;
    out.hit = fn(service, f, t, h) != 0;
    if (out.hit) out.at = {h[0], h[1], h[2]};
    return out;
}

}  // namespace uht::kexdark::raycast
