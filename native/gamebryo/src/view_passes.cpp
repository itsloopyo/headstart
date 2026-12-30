// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_passes.h"

#include <Windows.h>
#include <intrin.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "live.h"
#include "view_state.h"

namespace uht::gamebryo::view::passes {
namespace {

namespace log = cameraunlock::logging;

using RenderAccumulatorFn = void(__cdecl*)(void*, void*, std::uint32_t);
using SkyFn = void(__thiscall*)(void*, void*);
using FirstPersonFn = void(__thiscall*)(void*);

// The rig's share is logged again once it has moved this far, in units.
constexpr float kRigLogStep = 2.0f;
constexpr float kIdentityTolerance = 0.0001f;

RenderAccumulatorFn g_renderAccumulator = nullptr;
SkyFn g_sky = nullptr;
FirstPersonFn g_firstPerson = nullptr;
ULONGLONG g_weaponLoggedAt = 0;
ULONGLONG g_skyLoggedAt = 0;
V3 g_loggedRig{};
log::LogLimit g_weaponLines{6};
log::LogLimit g_skyLines{6};
log::LogLimit g_rigLines{24};

void __cdecl RenderAccumulator(void* camera, void* accumulator, std::uint32_t flags) {
    if (!g->weapon.valid || live::Failed()) {
        g_renderAccumulator(camera, accumulator, flags);
        return;
    }
    const std::optional<void*> weaponCamera = live::WeaponCamera();
    if (!weaponCamera || !camera || camera != *weaponCamera || !live::IsCamera(camera, "weapon NiCamera")) {
        g_renderAccumulator(camera, accumulator, flags);
        return;
    }
    auto* transform = reinterpret_cast<float*>(static_cast<std::uint8_t*>(camera) + live::L().cameraTransform);
    const auto* frustum = reinterpret_cast<const float*>(static_cast<std::uint8_t*>(camera) + live::L().cameraFrustum);
    float saved[12];
    std::memcpy(saved, transform, sizeof(saved));
    // The game gives this camera the world camera's rotation once it has set the world camera to the weapon's lens. That
    // leaves the world camera clean, except where SetCameraFov puts the pose back on it, as it does at a headset's lens.
    if (g->hasRotation && std::memcmp(transform, g->after, sizeof(g->after)) == 0) std::memcpy(transform, g->before, sizeof(g->before));
    g->weapon.Apply(transform, frustum[1], frustum[2]);
    const ULONGLONG now = GetTickCount64();
    if (now - g_weaponLoggedAt >= kReportEveryMs) {
        g_weaponLoggedAt = now;
        if (const char* more = g_weaponLines.Take())
            log::Line("weapon: lens %.3f %.3f against the world's %.3f %.3f, turned by %.3f %.3f %.3f%s", frustum[1], frustum[2],
                      g->weapon.tanX, g->weapon.tanY, g->weapon.rotation[0], g->weapon.rotation[1], g->weapon.rotation[2], more);
    }
    g_renderAccumulator(camera, accumulator, flags);
    std::memcpy(transform, saved, sizeof(saved));
}

// The sky dome is centred on the clean eye; it follows the lean only while the
// shader copies its transform into the GPU constants.
void __fastcall SetupSky(void* shader, void*, void* properties) {
    const Addresses& a = live::A();
    const auto* accumulator = *reinterpret_cast<std::uint8_t**>(a.currentAccumulator);
    if (live::Failed() || !g->hasPosition || !live::Object(shader, 4, live::B().skyVtable, "SkyShader") ||
        !live::Object(accumulator, live::L().accumulatorCamera + 4, live::B().accumulatorVtable, "sky accumulator")) {
        g_sky(shader, properties);
        return;
    }
    const auto* camera = *reinterpret_cast<std::uint8_t* const*>(accumulator + live::L().accumulatorCamera);
    if (!camera || camera + live::L().cameraPosition != reinterpret_cast<const std::uint8_t*>(g->position) ||
        !PositionStillPosed(g->position)) {
        g_sky(shader, properties);
        return;
    }
    const auto* pass = *reinterpret_cast<std::uint8_t**>(a.currentRenderPass);
    if (!live::Object(pass, 4, 0, "sky render pass")) {
        g_sky(shader, properties);
        return;
    }
    auto* geometry = *reinterpret_cast<std::uint8_t* const*>(pass);
    if (!live::Object(geometry, live::L().cameraPosition + 12, live::B().geometryVtables, "sky geometry")) {
        g_sky(shader, properties);
        return;
    }
    auto* at = reinterpret_cast<float*>(geometry + live::L().cameraPosition);
    float saved[3];
    std::memcpy(saved, at, sizeof(saved));
    for (int i = 0; i < 3; ++i) at[i] += g->positionAfter[i] - g->positionBefore[i];
    const ULONGLONG now = GetTickCount64();
    if (now - g_skyLoggedAt >= kReportEveryMs) {
        g_skyLoggedAt = now;
        if (const char* more = g_skyLines.Take())
            log::Line("sky: moved with the lean by %.2f %.2f %.2f units%s", g->positionAfter[0] - g->positionBefore[0],
                      g->positionAfter[1] - g->positionBefore[1], g->positionAfter[2] - g->positionBefore[2], more);
    }
    g_sky(shader, properties);
    std::memcpy(at, saved, sizeof(saved));
}

// Whether `parent` (an NiNode) carries no turn and no scale in its world
// transform, so a world offset adds straight onto its child's local translate.
bool Untransformed(const std::uint8_t* parent) {
    const Layout& l = live::L();
    const auto* m = reinterpret_cast<const float*>(parent + l.cameraTransform);
    const float scale = *reinterpret_cast<const float*>(parent + l.nodeWorldScale);
    bool untransformed = std::isfinite(scale) && std::fabs(scale - 1) < kIdentityTolerance;
    for (int n = 0; n < 9; ++n)
        untransformed = untransformed && std::isfinite(m[n]) && std::fabs(m[n] - (n % 4 == 0 ? 1.0f : 0.0f)) < kIdentityTolerance;
    return untransformed;
}

// The player update sets the first-person skeleton root's local translate to
// the player's position and then calls this, which updates the skeleton. The
// root's parent carries no transform, so a world offset adds straight on.
void __fastcall UpdateFirstPerson(std::uint8_t* player, void*) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != live::B().rigTranslationCaller) {
        g_firstPerson(player);
        return;
    }
    const V3 rig = g->rig.TakeRig(live::FirstPerson());
    const Layout& l = live::L();
    auto* root = player && player == live::Player() ? *reinterpret_cast<std::uint8_t**>(player + l.playerFirstPersonRoot) : nullptr;
    if ((rig.x != 0.0f || rig.y != 0.0f || rig.z != 0.0f) &&
        live::Object(root, l.nodeLocalPosition + 12, live::B().nodeVtables, "first-person NiNode")) {
        auto* parent = *reinterpret_cast<std::uint8_t**>(root + l.nodeParent);
        bool untransformed = !parent;
        if (parent && live::Object(parent, l.nodeWorldScale + 4, live::B().nodeVtables, "first-person parent"))
            untransformed = Untransformed(parent);
        if (!untransformed) {
            live::Reject("the first-person skeleton's parent turns or scales, so a world offset cannot be added to it");
            g_firstPerson(player);
            return;
        }
        auto* local = reinterpret_cast<float*>(root + l.nodeLocalPosition);
        if (std::fabs(rig.x - g_loggedRig.x) + std::fabs(rig.y - g_loggedRig.y) + std::fabs(rig.z - g_loggedRig.z) > kRigLogStep) {
            g_loggedRig = rig;
            if (const char* more = g_rigLines.Take())
                log::Line("rig: the first-person skeleton carries %.2f %.2f %.2f units of the lean%s", rig.x, rig.y, rig.z, more);
        }
        local[0] += rig.x;
        local[1] += rig.y;
        local[2] += rig.z;
    }
    g_firstPerson(player);
}

}  // namespace

void Install() {
    const Addresses& a = live::A();
    cameraunlock::hooks::CreateHookOrThrow(a.renderAccumulator, &RenderAccumulator, &g_renderAccumulator, "the weapon camera's draw");
    cameraunlock::hooks::CreateHookOrThrow(a.setupSkyGeometry, &SetupSky, &g_sky, "SkyShader's geometry upload");
    cameraunlock::hooks::CreateHookOrThrow(a.updateFirstPerson, &UpdateFirstPerson, &g_firstPerson, "the first-person skeleton update");
}

}  // namespace uht::gamebryo::view::passes
