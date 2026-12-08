// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/camera/lean_clamp.h>

#include "player.h"
#include "pose_applier.h"
#include "profile.h"
#include "ray_cast.h"

// Keeps a lean out of walls: a ray from the clean eye along the lean, cast with
// the player's own collision filter so the eye stops where the body would. After
// resident-evil-requiem-headtracking src/camera/lean_trace.cpp and
// src/camera/aim_trace.cpp CastFirstBlocking.
namespace uht::re {

class LeanTrace {
public:
    // Finds the cast methods. Throws naming what is missing.
    LeanTrace(const profile::Collision& collision, Player& player);

    // The query for this frame's Compute, cast with `ctx`. Game thread.
    view::LeanQuery Query(void* ctx);

private:
    static cameraunlock::camera::LeanObstruction Cast(void* self, const cameraunlock::math::Vec3& start,
                                                      const cameraunlock::math::Vec3& direction, float maxDistance);
    cameraunlock::camera::LeanObstruction Trace(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                                float maxDistance);
    void* Filter(void* ctx);
    // False when `query`, `result` or `filter` does not read as one. `hit` is false for a clear path.
    bool CastRay(void* ctx, void* query, void* result, void* filter, const float from[4], const float to[4], bool& hit, float point[3],
                 float normal[3]) const;

    using Getter = void* (*)(void* ctx, void* self);
    using Find = void* (*)(void* ctx, void* self, void* arg);
    using Setter = void (*)(void* ctx, void* self, void* value);

    Player* player_;
    RayCast ray_;
    const rt::Type* filterComponentType_ = nullptr;
    Find getComponent_ = nullptr;
    Getter getFilterInfo_ = nullptr;
    Setter setFilterInfo_ = nullptr;
    // Where a contact's via.vec3 position and normal start.
    int position_ = -1, normal_ = -1;

    void* ctx_ = nullptr;
    void* filterOf_ = nullptr;  // the player component the filter was read for
    void* filter_ = nullptr;
    bool saidNoFilter_ = false;
    bool stopped_ = false;
};

}  // namespace uht::re
