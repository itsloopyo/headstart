// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cull.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "sw_math.h"

namespace uht::stormworks::cull {

namespace {

namespace log = cameraunlock::logging;

using BuildFrustumFn = std::uintptr_t(__fastcall*)(void* planes, const void* camera, float aspect);

// The planes are built from the previous frame's pose: the renderer culls
// before the frame's first camera uniform reaches the GL hooks. A fast head
// turn moves several degrees in that time, so the tangents are widened to
// cover it and the parallax a lean adds up close (frustum_hook.cpp
// kTangentMargin, sized in game there).
constexpr double kTangentMargin = 1.15;
constexpr double kAspectTolerance = 1e-3;
constexpr double kFovTolerance = 0.02;
constexpr std::size_t kCopyBytes = 0x400;

BuildFrustumFn g_original = nullptr;
found::CameraFields g_fields;

SRWLOCK g_lock = SRWLOCK_INIT;
bool g_havePose = false;
double g_delta[16];
double g_aspect = 0.0;
double g_gameFovRad = 0.0;
double g_drawnFovRad = 0.0;

std::atomic<bool> g_loggedFirst{false};

float* Floats(void* camera, std::uint32_t offset) { return reinterpret_cast<float*>(static_cast<char*>(camera) + offset); }
double* Doubles(void* camera, std::uint32_t offset) { return reinterpret_cast<double*>(static_cast<char*>(camera) + offset); }

// The player's camera, not a spot light's shadow camera: the main viewport's
// aspect and the FOV the main camera is drawn at this frame, both measured
// from the uniforms the game uploads (frustum_hook.cpp IsMainCamera; the spot
// shadows are 1:1 at 0.349 rad).
bool IsMainCamera(const void* camera, float aspect) {
    if (!(g_aspect > 0.0) || !(g_gameFovRad > 0.0)) return false;
    if (std::fabs(aspect - g_aspect) > kAspectTolerance * g_aspect) return false;
    const float fov = *reinterpret_cast<const float*>(static_cast<const char*>(camera) + g_fields.fov);
    return std::fabs(fov - g_gameFovRad) <= kFovTolerance * g_gameFovRad;
}

// Turns the copy into the drawn camera: the view H * V of the camera's own
// basis, and the drawn FOV widened by the margin.
void Pose(void* copy) {
    if (g_havePose)
        TurnCameraFields(g_delta, Floats(copy, g_fields.right), Floats(copy, g_fields.up), Floats(copy, g_fields.forward),
                         Doubles(copy, g_fields.position));
    *Floats(copy, g_fields.fov) = static_cast<float>(2.0 * std::atan(std::tan(g_drawnFovRad * 0.5) * kTangentMargin));
}

std::uintptr_t __fastcall Detour(void* planes, const void* camera, float aspect) {
    alignas(16) unsigned char copy[kCopyBytes];
    bool adjusted = false;
    AcquireSRWLockShared(&g_lock);
    if ((g_havePose || g_drawnFovRad != g_gameFovRad) && IsMainCamera(camera, aspect)) {
        std::memcpy(copy, camera, g_fields.End());
        Pose(copy);
        adjusted = true;
    }
    ReleaseSRWLockShared(&g_lock);
    if (adjusted && !g_loggedFirst.exchange(true)) {
        log::Line("cull: the main camera's frustum is built from the drawn view (thread %lu)", GetCurrentThreadId());
    }
    return g_original(planes, adjusted ? copy : camera, aspect);
}

}  // namespace

void Install(std::uintptr_t moduleBase, const found::FrustumBuilder& builder) {
    if (builder.camera.End() > kCopyBytes)
        throw std::runtime_error("the frustum builder reads the camera out to +" + std::to_string(builder.camera.End()) +
                                 ", past the copy the cull detour keeps");
    g_fields = builder.camera;
    cameraunlock::hooks::InstallHookOrThrow(moduleBase + builder.rva, &Detour, &g_original, "the frustum builder");
}

void Publish(const double* delta, double aspect, double gameVerticalDeg, double drawnVerticalDeg) {
    AcquireSRWLockExclusive(&g_lock);
    g_havePose = delta != nullptr;
    if (delta) std::memcpy(g_delta, delta, sizeof g_delta);
    g_aspect = aspect;
    g_gameFovRad = gameVerticalDeg * kDeg;
    g_drawnFovRad = drawnVerticalDeg * kDeg;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace uht::stormworks::cull
