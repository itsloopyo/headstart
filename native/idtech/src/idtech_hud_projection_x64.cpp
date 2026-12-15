// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <atomic>
#include <cstdint>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "idtech_world_parts.h"

// The Flash HUD's world markers (idtech_world.h, hud::InstallHudProjection).
namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

void* g_original = nullptr;
std::uintptr_t g_matrix = 0;
std::atomic<bool> g_saidCarried{false}, g_saidNoView{false};

using ProjectFn = std::uint64_t(__fastcall*)(const idt::Vec3*, const void*, float*);

std::uint64_t __fastcall ProjectDetour(const idt::Vec3* world, const void* context, float* screen) {
    const auto original = reinterpret_cast<ProjectFn>(g_original);
    FrameView v;
    const AimPlace aim = AimNow(v);
    if (GetTickCount64() - aim.at > kAimStaleMs || SameView(v.cleanEye, v.cleanAxis, v.drawnEye, v.drawnAxis))
        return original(world, context, screen);
    FrameView now;
    if (!ViewOfProjection(reinterpret_cast<const float*>(g_matrix), now.cleanEye, now.cleanAxis)) {
        if (!g_saidNoView.exchange(true)) log::Line("hud: the world markers' matrix holds no view, so a marker was drawn where the game put it");
        return original(world, context, screen);
    }
    now.drawnEye = now.cleanEye;
    now.drawnAxis = now.cleanAxis;
    CarryPose(v, now.drawnEye, now.drawnAxis);
    const idt::Vec3 point = AsCleanViewSees(now, *world);
    if (!g_saidCarried.exchange(true)) log::Line("hud: a world marker is projected as the view turned by the head sees it");
    return original(&point, context, screen);
}

}  // namespace

void hud::InstallHudProjection(const HudProjection& found) {
    g_matrix = found.matrix;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.project), reinterpret_cast<void*>(&ProjectDetour), &g_original,
                                            "the HUD's world marker projection");
}

}  // namespace uht::idtech::world
