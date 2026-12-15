// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/unreal/ue_math.h>

#include "fb_math.h"

// The arithmetic of turning the character's neck and head bones, with no game in it.
//
// A bone's turn is a quaternion x, y, z, w against its parent's, and the turns from the root down, parent first,
// multiply into the bone's turn in the world: in rig run g1 (2026-12-15) Isaac's ten from the root to the head came to
// the matrix the game's head bone getter gave, to within the few degrees he moved between the two readings.
namespace uht::frostbite {

namespace cu = ::cameraunlock::unreal;

// A turn of the shared frame's, as the game's world has it. The two frames are mirror images (nd_math.h ToSharedDir),
// so the axis goes across as a direction does and then points the other way.
inline cu::FQuat4d ToGameTurn(const cu::FQuat4d& q) {
    const V3 axis = nd::FromSharedDir({q.X, q.Y, q.Z});
    return {-axis.x, -axis.y, -axis.z, q.W};
}

// `v` turned by a turn of the game's world.
inline V3 InGame(const cu::FQuat4d& q, const V3& v) {
    const cu::FVector r = cu::QuatRotateVec(q, {v.x, v.y, v.z});
    return {r.X, r.Y, r.Z};
}

// The turn, in the game's world, of a head facing along `ahead` by the tracked yaw, pitch and roll (degrees, the shared
// frame's signs), `share` of it, held to a neck's limits. Nothing for a head facing so nearly straight up or down that
// it has no heading to lay the turn on.
inline std::optional<cu::FQuat4d> HeadTurn(const V3& ahead, double yaw, double pitch, double roll, double share) {
    const cu::FVector f = nd::ToSharedDir(ahead);
    if (!(std::hypot(f.X, f.Y) > 0.05)) return std::nullopt;
    return ToGameTurn(::cameraunlock::camera::head_bones::WorldTurn(std::atan2(f.Y, f.X) * nd::kDegPerRad, yaw, pitch, roll, share));
}

// The neck's and the head's own turns. The head hangs from the neck.
struct NeckAndHead {
    cu::FQuat4d neck, head;
};

// `posed` with the head turned by `turn` in the game's world, the neck taking kNeckShare of it. `above` is the turn in
// the world of the bone the neck hangs from.
inline NeckAndHead TurnNeckAndHead(const cu::FQuat4d& above, const NeckAndHead& posed, const cu::FQuat4d& turn) {
    const cu::FQuat4d neckTurn = cu::QuatScaleTurn(turn, ::cameraunlock::camera::head_bones::kNeckShare);
    const cu::FQuat4d neckWorld = cu::QuatMul(above, posed.neck), headWorld = cu::QuatMul(neckWorld, posed.head);
    const cu::FQuat4d turnedNeck = cu::QuatMul(neckTurn, neckWorld), turnedHead = cu::QuatMul(turn, headWorld);
    return {cu::QuatNormalized(cu::QuatMul(cu::QuatInv(above), turnedNeck)), cu::QuatNormalized(cu::QuatMul(cu::QuatInv(turnedNeck), turnedHead))};
}

// A turn as the game keeps it.
struct Quat {
    float x, y, z, w;
};
static_assert(sizeof(Quat) == 16);

inline bool Same(const Quat& a, const Quat& b) { return std::memcmp(&a, &b, sizeof a) == 0; }
inline cu::FQuat4d Wide(const Quat& q) { return cu::QuatNormalized({q.x, q.y, q.z, q.w}); }
inline Quat Narrow(const cu::FQuat4d& q) {
    return {static_cast<float>(q.X), static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.W)};
}
// A bone's turn as the game posed it and as it was left, so a pose the game hands over again without posing it anew is
// turned from the game's own and not twice.
struct Written {
    std::uintptr_t at = 0;
    Quat posed{}, left{};
};

// The turn the game posed the bone at `at` with, when `now` is what it holds.
inline Quat PosedTurn(const Written& kept, std::uintptr_t at, const Quat& now) { return kept.at == at && Same(now, kept.left) ? kept.posed : now; }

}  // namespace uht::frostbite
