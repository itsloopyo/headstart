// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/math/vec3.h>

#include "discovery/block_access.h"
#include "discovery/entity_access.h"
#include "discovery/hit_layout.h"
#include "discovery/image_scan.h"

// Keeps a lean out of blocks: the pose applier's world query, answered from the
// blocks round the eye and the game's own collision shape for each.
namespace uht::bedrock::lean {

// What one frame's query needs, gathered before the pose is computed.
struct Frame {
    bool ready = false;
    // The clean eye and aim, metres in the world: the start and direction of
    // the level's pick, which is cast from the eye along the aim.
    float eye[3] = {};
    float forward[3] = {};
    void* blockSource = nullptr;
};

// `radiusCm` is the standoff kept from a block's collision box, which must
// exceed the near clip plane.
void Init(const discovery::ModuleImage& image, const discovery::EntityAccess& entities,
          const discovery::BlockAccess& access, double radiusCm);

// Whether the lean can be kept out of blocks at all in this build.
bool Available();

// Fills `frame` for `self` (the renderer setupCamera runs on) from the
// level's pick, laid out as `layout`; `ready` stays false when the player's
// BlockSource does not read.
void Prepare(void* self, const unsigned char* hitResult, const discovery::HitLayout& layout, Frame& frame);

// A LeanQueryFn; `context` is the Frame.
cameraunlock::camera::LeanObstruction Query(void* context, const cameraunlock::math::Vec3& start,
                                            const cameraunlock::math::Vec3& direction, float maxDistance);

}  // namespace uht::bedrock::lean
