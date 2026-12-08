// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "combine/discovery.h"
#include "combine/mirror/mirror_glass.h"
#include "combine/mirror/mirror_math.h"

#include <cstdint>
#include <vector>

namespace uht::saber::combine::mirror {

// How the engine places one vertex: the weighted sum of where each of its bones
// carries it.
struct SkinnedVertex {
    int count;
    int bone[4];
    float weight[4];
    Vec3 local[4];  // the vertex in each bone's frame
};

// One mirror of the player's truck as it stands this frame.
struct WorldGlass {
    std::vector<Vec3> vertices;  // triangle list
    Plane plane;                 // faces the driver
    Vec3 centre;
    // The engine's record of the bone the mirror hangs on.
    std::uintptr_t bone;
    // The world matrix of that bone's parent, the part of the truck the
    // mirror is hinged to.
    Mat4 mount;
};

// Collapses the mirror bones of `mirrors` to a point, so the mirror heads are
// not drawn, until the returned state is handed to RestoreMirrorBones. Seen
// from the camera reflected in a glass, its own head stands between the camera
// and the glass, and the other head is no part of what a mirror shows.
struct HiddenBones {
    std::vector<std::uintptr_t> bones;
    std::vector<Mat4> worlds;
};
HiddenBones HideMirrorBones(const std::vector<WorldGlass>& mirrors);
void RestoreMirrorBones(const HiddenBones& hidden);

// Hands over what discovery found of the truck's layout, and the game's module,
// whose RTTI the truck and its model are checked by. Before PlayerMirrors.
void SetTruckLayout(const TruckLayout& layout, std::uintptr_t module);

// The player's truck's side mirrors this frame, in world space, through the
// player record held in `player_slot`. Empty when there is no player truck.
// A read that fails, or a truck or model that is not one by its RTTI, turns the
// mirrors off for good with a line in the log.
// The glass of each truck model is found once, from the mesh the engine skins
// onto its mirror bones, and kept.
std::vector<WorldGlass> PlayerMirrors(std::uintptr_t player_slot);

}  // namespace uht::saber::combine::mirror
