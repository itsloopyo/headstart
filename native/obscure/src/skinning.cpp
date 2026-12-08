// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "skinning.h"

#include <Windows.h>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "bones.h"
#include "camera.h"
#include "discover.h"

namespace uht::obscure::skinning {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

using SkinMeshFn = void(__fastcall*)(void* self, void* edx);
using MeshDestroyFn = void(__fastcall*)(void* self);

constexpr int kSeats = character::kPlayers;

// In first person a hand this near the head (an idle's hand at the neck)
// would be drawn across the eye, so that forearm is drawn at its elbow.
constexpr double kHandNearHeadCm = 30.0;

SkinMeshFn g_skinMesh = nullptr;
MeshDestroyFn g_destroyMesh = nullptr;

// Each player's turns as the level draw last worked them out for the level
// world `turnsWorld`, and the live meshes skinned through that player's
// skeleton. The lock is held over every skinning, since the mesh destructor
// that takes a mesh out of the lists may run on another thread. Made once in
// Install and never freed.
struct State {
    std::mutex lock;
    Turns turns[kSeats];
    std::uintptr_t turnsWorld = 0;
    std::uintptr_t skeletons[kSeats]{};
    std::vector<std::uintptr_t> meshes[kSeats];
    std::uintptr_t loggedUnskinned[kSeats]{};
    // Per player, which of its arms its own first-person view last hid (bit 0 left, bit 1 right).
    unsigned armsHidden[kSeats] = {};
    bool loggedSkinThread = false, loggedDestroyThread = false;
};
State* g = nullptr;

void LogThreadOnce(bool& logged, const char* what) {
    if (logged) return;
    logged = true;
    log::Line("view: %s runs on thread %lu", what, GetCurrentThreadId());
}

std::uintptr_t SkeletonOf(std::uintptr_t mesh) { return code::U32(mesh + found::Get().body.value->meshSkeleton); }

// Skins `mesh` with its player's turns, and with that player's neck and head
// at the neck's root when it is player `collapseSeat`'s. The body turns last,
// so what was gathered at the neck turns with it. Whose mesh it
// is comes from the game's players as they are now. The caller holds the lock.
void SkinAs(std::uintptr_t mesh, void* edx, int collapseSeat, bool remember) {
    const std::uintptr_t skeleton = SkeletonOf(mesh);
    bones::Skins skins;
    for (int i = 0; i < kSeats; ++i) {
        // Most meshes the game skins are not a player's, so the bones are walked for a match only.
        if (character::Skeleton(i) != skeleton) continue;
        const auto body = character::Of(i);
        if (!body || body->skeleton != skeleton) continue;
        if (remember) {
            if (g->skeletons[i] != skeleton) {
                g->skeletons[i] = skeleton;
                g->meshes[i].clear();
            }
            auto& meshes = g->meshes[i];
            if (std::find(meshes.begin(), meshes.end(), mesh) == meshes.end()) meshes.push_back(mesh);
        }
        const bool fresh = g->turnsWorld == camera::LevelWorld();
        if (fresh && g->turns[i].head) skins.Turn(*body, *g->turns[i].head);
        if (collapseSeat == i) {
            const unsigned hidden = skins.Collapse(*body, kHandNearHeadCm / kCmPerUnit);
            if (hidden != g->armsHidden[i]) {
                g->armsHidden[i] = hidden;
                log::Line("view: player %d's own arms near the eye: left %s, right %s", i + 1, hidden & 1 ? "hidden" : "drawn",
                          hidden & 2 ? "hidden" : "drawn");
            }
        }
        if (fresh && g->turns[i].body) skins.TurnBody(*body, *g->turns[i].body, true);
        break;
    }
    g_skinMesh(reinterpret_cast<void*>(mesh), edx);
}

void __fastcall SkinMesh(void* self, void* edx) {
    LogThreadOnce(g->loggedSkinThread, "the skinning");
    std::lock_guard<std::mutex> lock(g->lock);
    SkinAs(reinterpret_cast<std::uintptr_t>(self), edx, -1, true);
}

void __fastcall DestroyMesh(void* self) {
    LogThreadOnce(g->loggedDestroyThread, "the skin mesh destructor");
    {
        std::lock_guard<std::mutex> lock(g->lock);
        for (auto& meshes : g->meshes)
            meshes.erase(std::remove(meshes.begin(), meshes.end(), reinterpret_cast<std::uintptr_t>(self)), meshes.end());
    }
    g_destroyMesh(self);
}

}  // namespace

void Install() {
    g = new State();
    const found::Body& body = *found::Get().body.value;
    cameraunlock::hooks::InstallHookOrThrow(body.skin, reinterpret_cast<void*>(&SkinMesh), &g_skinMesh, "CZoeGeometrySkinMeshDX9::Skin");
    cameraunlock::hooks::InstallHookOrThrow(body.meshDestroy, reinterpret_cast<void*>(&DestroyMesh), &g_destroyMesh, "CZoeGeometrySkinMeshDX9's destructor");
    log::Line("view: the skinning (%p) and the skin mesh destructor (%p) hooked", reinterpret_cast<void*>(body.skin),
              reinterpret_cast<void*>(body.meshDestroy));
}

void SetTurns(const Turns (&turns)[kSeats], std::uintptr_t world) {
    std::lock_guard<std::mutex> lock(g->lock);
    for (int i = 0; i < kSeats; ++i) g->turns[i] = turns[i];
    g->turnsWorld = world;
    for (const auto& meshes : g->meshes)
        for (const std::uintptr_t mesh : meshes) SkinAs(mesh, nullptr, -1, false);
}

void Again(int seat, const character::Pose& body, bool collapsed) {
    std::lock_guard<std::mutex> lock(g->lock);
    if (g->skeletons[seat] != body.skeleton || g->meshes[seat].empty()) {
        if (g->loggedUnskinned[seat] != body.skeleton) {
            g->loggedUnskinned[seat] = body.skeleton;
            log::Line("view: player %d's own head is not hidden yet: the game has not skinned a mesh through skeleton %p",
                      seat + 1, reinterpret_cast<void*>(body.skeleton));
        }
        return;
    }
    for (const std::uintptr_t mesh : g->meshes[seat]) {
        if (SkeletonOf(mesh) != body.skeleton)
            throw std::runtime_error("a mesh kept for player " + std::to_string(seat + 1) +
                                     " is skinned through another skeleton now");
        SkinAs(mesh, nullptr, collapsed ? seat : -1, false);
    }
}

}  // namespace uht::obscure::skinning
