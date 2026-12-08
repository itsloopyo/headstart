// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "zoe.h"

// A local player's character as the frame about to be drawn has it: where its
// head bone is and which way the character faces, in the world.
namespace uht::obscure::character {

// The game's local players: player one and player two.
constexpr int kPlayers = 2;

struct Pose {
    V3 head;     // the Head bone's origin, world units
    V3 forward;  // the facing on the ground plane, unit length
    // The CZoeSkeleton, its Neck and Head CZoeBones, and the bone the Neck
    // hangs from.
    std::uintptr_t skeleton = 0, neckBone = 0, headBone = 0, belowNeckBone = 0;
    // The skeleton's bone array and count, and each arm's (left, right)
    // Forearm and Hand bone index, -1 when it has none.
    std::uintptr_t bones = 0;
    std::uint32_t boneCount = 0;
    std::int32_t forearm[2] = {-1, -1}, hand[2] = {-1, -1};
};

// Bone `index` of `body`'s skeleton.
std::uintptr_t Bone(const Pose& body, std::int32_t index);
// Whether bone `index` is `ancestor` or hangs below it.
bool Below(const Pose& body, std::int32_t index, std::int32_t ancestor);

// What the skin draws the Head bone's vertices with: inverse bind times the
// animated matrix, 4 rows of 4 floats.
float* SkinMatrix(std::uintptr_t bone);
// The animated matrix, in skeleton space.
float* BoneMatrix(std::uintptr_t bone);
// The animated matrix's origin row: the bone's origin in skeleton space.
const float* Origin(std::uintptr_t bone);
// The skeleton's world matrix, 4 rows of 4 floats.
const float* World(std::uintptr_t skeleton);

// A skin matrix that draws every vertex at `origin` (skeleton space).
void Collapse(float* skin, const float* origin);

// Player `player` (0 or 1) once it controls a character with a skeleton that
// has a Neck and a Head, else nothing. Logs each new skeleton's bones once.
std::optional<Pose> Of(int player);
// The skeleton of player `player`'s character, 0 with none: Of's skeleton
// without the walk over its bones.
std::uintptr_t Skeleton(int player);

// The Head bone's model-space origin taken through a skeleton's world matrix
// (rows: model X, Y, Z, then the origin; model X is the facing).
Pose FromSkeleton(const float* world, const float* headTranslation);

}  // namespace uht::obscure::character
