// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "character.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

#include <cameraunlock/logging/file_log.h>

#include "discover.h"

namespace uht::obscure::character {
namespace {

const found::Body& B() { return *found::Get().body.value; }

using code::U32;

const char* Name(std::uintptr_t bone) { return reinterpret_cast<const char*>(U32(bone + B().boneName)); }
std::int32_t Parent(std::uintptr_t bone) { return *reinterpret_cast<const std::int32_t*>(bone + B().boneParent); }

// Of runs on the level draw's thread, the skinning's and the dev watch's.
std::mutex g_loggedLock;
std::unordered_set<std::uintptr_t> g_logged;

void LogBones(int player, std::uintptr_t skeleton, std::uintptr_t bones, std::uint32_t count) {
    {
        std::lock_guard<std::mutex> lock(g_loggedLock);
        if (!g_logged.insert(skeleton).second) return;
    }
    std::string list;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uintptr_t bone = bones + i * B().boneSize;
        list += " " + std::to_string(i) + ":" + (Name(bone) ? Name(bone) : "?") + "<" + std::to_string(Parent(bone));
    }
    ::cameraunlock::logging::Line("character: player %d's skeleton %p has %u bones (index:name<parent):%s", player + 1,
                                  reinterpret_cast<void*>(skeleton), count, list.c_str());
}

}  // namespace

float* SkinMatrix(std::uintptr_t bone) { return reinterpret_cast<float*>(bone + B().boneSkin); }
float* BoneMatrix(std::uintptr_t bone) { return reinterpret_cast<float*>(bone + B().boneMatrix); }
const float* Origin(std::uintptr_t bone) { return reinterpret_cast<const float*>(bone + B().boneOrigin); }
const float* World(std::uintptr_t skeleton) { return reinterpret_cast<const float*>(skeleton + B().skeletonWorld); }

void Collapse(float* skin, const float* origin) {
    for (int i = 0; i < 12; ++i) skin[i] = 0;
    skin[12] = origin[0];
    skin[13] = origin[1];
    skin[14] = origin[2];
    skin[15] = 1;
}

Pose FromSkeleton(const float* world, const float* t) {
    const V3 x = Load(world), y = Load(world + 4), z = Load(world + 8), origin = Load(world + 12);
    Pose p;
    p.head = {origin.x + x.x * t[0] + y.x * t[1] + z.x * t[2], origin.y + x.y * t[0] + y.y * t[1] + z.y * t[2],
              origin.z + x.z * t[0] + y.z * t[1] + z.z * t[2]};
    const double n = std::sqrt(x.x * x.x + x.y * x.y);
    p.forward = {x.x / n, x.y / n, 0};
    return p;
}

std::uintptr_t Skeleton(int player) {
    if (!found::Get().body.value) return 0;
    const std::uintptr_t real = found::RealPlayer(player);
    if (!real) return 0;
    const std::uintptr_t human = U32(real + found::Get().core.playerCharacter);
    return human ? U32(human + B().characterSkeleton) : 0;
}

std::optional<Pose> Of(int player) {
    const std::uintptr_t skeleton = Skeleton(player);
    if (!skeleton) return std::nullopt;
    const std::uintptr_t bones = U32(skeleton + B().bones);
    const std::uint32_t count = U32(skeleton + B().boneCount);
    LogBones(player, skeleton, bones, count);
    std::int32_t head = -1, neck = -1, forearm[2] = {-1, -1}, hand[2] = {-1, -1};
    for (std::uint32_t i = 0; i < count; ++i) {
        const char* name = Name(bones + i * B().boneSize);
        if (!name) continue;
        const auto index = static_cast<std::int32_t>(i);
        if (std::strcmp(name, "Head") == 0) head = index;
        if (std::strcmp(name, "Neck") == 0) neck = index;
        if (std::strcmp(name, "L Forearm") == 0) forearm[0] = index;
        if (std::strcmp(name, "R Forearm") == 0) forearm[1] = index;
        if (std::strcmp(name, "L Hand") == 0) hand[0] = index;
        if (std::strcmp(name, "R Hand") == 0) hand[1] = index;
    }
    if (head < 0 || neck < 0) return std::nullopt;
    const std::int32_t belowNeck = Parent(bones + neck * B().boneSize);
    if (belowNeck < 0) return std::nullopt;
    Pose p = FromSkeleton(World(skeleton), Origin(bones + head * B().boneSize));
    p.skeleton = skeleton;
    p.headBone = bones + head * B().boneSize;
    p.neckBone = bones + neck * B().boneSize;
    p.belowNeckBone = bones + belowNeck * B().boneSize;
    p.bones = bones;
    p.boneCount = count;
    for (int side = 0; side < 2; ++side) {
        p.forearm[side] = forearm[side];
        p.hand[side] = hand[side];
    }
    return p;
}

std::uintptr_t Bone(const Pose& body, std::int32_t index) { return body.bones + static_cast<std::uint32_t>(index) * B().boneSize; }

bool Below(const Pose& body, std::int32_t index, std::int32_t ancestor) {
    // A parent always comes before its child, so the walk ends within count steps.
    for (std::uint32_t steps = 0; index >= 0 && steps <= body.boneCount; ++steps) {
        if (index == ancestor) return true;
        index = Parent(Bone(body, index));
    }
    return false;
}

}  // namespace uht::obscure::character
