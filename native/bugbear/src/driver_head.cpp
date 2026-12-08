// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "driver_head.h"

#include <cstring>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include <cameraunlock/camera/head_bones.h>
#include "hook.h"
#include "rig_turn.h"

namespace uht::bugbear::head {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;
using cameraunlock::memory::SafeRead;

using DriverUpdateFn = void(__fastcall*)(void*, void*);
// Every skin build is called through three arguments. One that takes two
// (rig, out) never reads r8, so the third passes through it untouched.
using SkinBuildFn = void(__fastcall*)(void*, void*, void*);

// DiscoverDriverRig finds one or two.
constexpr std::size_t kMaxSkinBuilds = 2;

DriverUpdateFn g_originalUpdate = nullptr;
SkinBuildFn g_originalSkin[kMaxSkinBuilds] = {};

DriverRig g_rig;
profile::Head g_head;
const uht::view::PoseApplier* g_applier = nullptr;
CameraPosition g_camera = nullptr;

// The driver whose update is running, for the skin build it calls.
thread_local std::uintptr_t t_driver = 0;

// Every car carries two drivers (the chase cameras' and the cockpit's), on
// nodes a hand's width apart, so the player's are the ones within this of the
// node nearest the camera.
constexpr float kSameCar = 1.0f;
// The nearest node is taken again from scratch after this many skin builds
// without it, as when the player's car is rebuilt after a wreck.
constexpr int kNearestStale = 256;

std::uintptr_t g_nearest = 0;
float g_nearestPos[3] = {};
float g_nearestDistSq = 0;
int g_sinceNearest = 0;
bool g_loggedTurning = false;

// Turns a model matrix's axes by q, and its position by q about `pivot`.
void TurnAbout(float* m, const cu::FQuat4d& q, const float* pivot) {
    for (int row = 0; row < 3; ++row) {
        float* a = m + row * 4;
        const cu::FVector r = cu::QuatRotateVec(q, {a[0], a[1], a[2]});
        a[0] = static_cast<float>(r.X);
        a[1] = static_cast<float>(r.Y);
        a[2] = static_cast<float>(r.Z);
    }
    const cu::FVector d = cu::QuatRotateVec(q, {m[12] - pivot[0], m[13] - pivot[1], m[14] - pivot[2]});
    m[12] = pivot[0] + static_cast<float>(d.X);
    m[13] = pivot[1] + static_cast<float>(d.Y);
    m[14] = pivot[2] + static_cast<float>(d.Z);
}

void TakeNearest(std::uintptr_t node, float distSq, const float* pos) {
    g_nearest = node;
    g_nearestDistSq = distSq;
    std::memcpy(g_nearestPos, pos, sizeof(g_nearestPos));
    g_sinceNearest = 0;
}

bool IsPlayers(std::uintptr_t driver) {
    std::uintptr_t node = 0;
    float world[16];
    float cam[3];
    if (!SafeRead(driver + g_rig.node, node) || node == 0 || !SafeRead(node + g_rig.nodeMatrix, world) || !g_camera(cam)) return false;
    const float* p = world + 12;
    const float distSq = (p[0] - cam[0]) * (p[0] - cam[0]) + (p[1] - cam[1]) * (p[1] - cam[1]) + (p[2] - cam[2]) * (p[2] - cam[2]);
    if (node == g_nearest || g_nearest == 0 || distSq < g_nearestDistSq || ++g_sinceNearest > kNearestStale) TakeNearest(node, distSq, p);
    const float dx = p[0] - g_nearestPos[0], dy = p[1] - g_nearestPos[1], dz = p[2] - g_nearestPos[2];
    return dx * dx + dy * dy + dz * dz < kSameCar * kSameCar;
}

void __fastcall DriverUpdateDetour(void* driver, void* frame) {
    t_driver = reinterpret_cast<std::uintptr_t>(driver);
    g_originalUpdate(driver, frame);
    t_driver = 0;
}

template <std::size_t I>
void __fastcall SkinBuildDetour(void* rig, void* out, void* offset) {
    pose::HeadPose pose;
    const std::uintptr_t r = reinterpret_cast<std::uintptr_t>(rig);
    std::uintptr_t driverRig = 0, bones = 0;
    std::int32_t count = 0, neck = -1, head = -1;
    const bool turn = t_driver != 0 && g_applier->Last(pose) && SafeRead(t_driver + g_rig.rig, driverRig) && driverRig == r &&
                      SafeRead(r + g_rig.bones, bones) && bones != 0 && SafeRead(r + g_rig.boneCount, count) &&
                      SafeRead(r + g_rig.neck, neck) && SafeRead(r + g_rig.head, head) && neck >= 0 && head >= 0 && neck < count &&
                      head < count && IsPlayers(t_driver);
    if (!turn) {
        g_originalSkin[I](rig, out, offset);
        return;
    }
    // In Wreckfest 2's driver rig the head is the neck's only child and nothing
    // hangs below the head, so these two are all the turn moves.
    float* neckM = reinterpret_cast<float*>(bones + static_cast<std::uintptr_t>(neck) * g_rig.boneStride + g_rig.boneModel);
    float* headM = reinterpret_cast<float*>(bones + static_cast<std::uintptr_t>(head) * g_rig.boneStride + g_rig.boneModel);
    float savedNeck[16], savedHead[16];
    std::memcpy(savedNeck, neckM, sizeof(savedNeck));
    std::memcpy(savedHead, headM, sizeof(savedHead));

    // The turn is the car's, as the cockpit view's is.
    const cu::FQuat4d turnBy = RigTurn(g_head, pose);
    const cu::FQuat4d neckTurn = cu::QuatScaleTurn(turnBy, head_bones::kNeckShare);
    const cu::FQuat4d headTurn = cu::QuatNormalized(cu::QuatMul(turnBy, cu::QuatInv(neckTurn)));
    const float neckPivot[3] = {neckM[12], neckM[13], neckM[14]};
    TurnAbout(neckM, neckTurn, neckPivot);
    TurnAbout(headM, neckTurn, neckPivot);
    const float headPivot[3] = {headM[12], headM[13], headM[14]};
    TurnAbout(headM, headTurn, headPivot);
    if (!g_loggedTurning) {
        g_loggedTurning = true;
        log::Line("head: turning the player's driver (rig 0x%llX, neck bone %d, head bone %d)", static_cast<unsigned long long>(r), neck,
                  head);
    }

    g_originalSkin[I](rig, out, offset);
    std::memcpy(neckM, savedNeck, sizeof(savedNeck));
    std::memcpy(headM, savedHead, sizeof(savedHead));
}

constexpr SkinBuildFn kSkinDetours[kMaxSkinBuilds] = {&SkinBuildDetour<0>, &SkinBuildDetour<1>};

}  // namespace

void Install(const DriverRig& rig, const profile::Head& head, std::uintptr_t moduleBase, const uht::view::PoseApplier& applier,
             CameraPosition camera) {
    g_rig = rig;
    g_head = head;
    g_applier = &applier;
    g_camera = camera;
    Hook(moduleBase + rig.driverUpdate, &DriverUpdateDetour, &g_originalUpdate, "the driver update");
    for (std::size_t i = 0; i < rig.skinBuilds.size(); ++i)
        Hook(moduleBase + rig.skinBuilds[i], kSkinDetours[i], &g_originalSkin[i], "a driver skin build");
    log::Line("head: made the hooks on the driver update and %zu skin build%s", rig.skinBuilds.size(), rig.skinBuilds.size() == 1 ? "" : "s");
}

}  // namespace uht::bugbear::head
