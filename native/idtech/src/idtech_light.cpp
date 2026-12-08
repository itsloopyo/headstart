// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <atomic>
#include <cstdint>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "idtech_world_parts.h"
#include "live_light.h"

// The torch follows the head (idtech_world.h, light).
namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;
using idt::Mat3;
using idt::Vec3;

Discovery::LightFields g_fields;
void* g_lightOriginal = nullptr;
std::atomic<bool> g_lightArmed{false};

void Rows(const Mat3& m, float (*out)[4]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) out[i][j] = j < 3 ? m.m[i * 3 + j] : 0.0f;
}

// The light's axis turned about its origin, and its origin about the drawn
// eye, by the multiplied turn. The clean eye is the last frame's: the game
// places its lights before it draws.
void TurnLight(const FrameView& t, Mat3& axis, Vec3& origin) {
    float clean[3][4], drawn[3][4], carried[3][4];
    Rows(t.cleanAxis, clean);
    Rows(t.drawnAxis, drawn);
    Rows(axis, carried);
    ::cameraunlock::effects::CarryTurn(carried, clean, drawn, uht::view::LightMultiplier());
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) axis.m[i * 3 + j] = carried[i][j];

    float offset[3][4] = {{origin.x - t.cleanEye.x, origin.y - t.cleanEye.y, origin.z - t.cleanEye.z, 0}, {}, {}};
    ::cameraunlock::effects::CarryTurn(offset, clean, drawn, uht::view::LightMultiplier());
    origin = {t.drawnEye.x + offset[0][0], t.drawnEye.y + offset[0][1], t.drawnEye.z + offset[0][2]};
}

// Said every 5 s while the view is turned, the first kTurnReports times.
void NoteTurned(const FrameView& t, std::int32_t handle, const Mat3& before, const Mat3& after) {
    constexpr int kTurnReports = 12;
    static std::atomic<int> reports{0};
    static std::atomic<ULONGLONG> lastAt{0};
    if (reports.load(std::memory_order_relaxed) >= kTurnReports) return;
    const ULONGLONG now = GetTickCount64();
    if (now - lastAt.load() < 5000) return;
    float clean[3][4], drawn[3][4], a[3][4], b[3][4];
    Rows(t.cleanAxis, clean);
    Rows(t.drawnAxis, drawn);
    Rows(before, a);
    Rows(after, b);
    const double view = ::cameraunlock::effects::BasisTurnDegrees(clean, drawn);
    if (view < 1.0) return;
    lastAt.store(now);
    const int n = reports.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > kTurnReports) return;
    log::Line("light: view light %d (viewID %d) turned %.1f deg for a head turn of %.1f deg", handle, t.viewId,
              ::cameraunlock::effects::BasisTurnDegrees(a, b), view);
    if (n == kTurnReports) log::Line("light: view light turns said %d times, no longer logged", kTurnReports);
}

// What one call turned, to put back and to report once the light is back.
struct Turned {
    FrameView view;
    Mat3 savedAxis, turnedAxis;
    Vec3 savedOrigin;
};

// Pre-call: the light written in place, and what it held, to put back.
bool Before(std::uintptr_t light, Turned& out) {
    if (!light) return false;
    // The light's own fields first: most lights are no view's, and the view
    // is read under a lock.
    const std::int32_t allowInView = *reinterpret_cast<const std::int32_t*>(light + static_cast<std::uintptr_t>(g_fields.allowInView));
    if (allowInView <= 0 || *reinterpret_cast<const std::uint8_t*>(light + static_cast<std::uintptr_t>(g_fields.pointLight))) return false;
    out.view = ViewNow();
    if (out.view.viewId != allowInView) return false;
    Mat3& axis = *reinterpret_cast<Mat3*>(light + static_cast<std::uintptr_t>(g_fields.axis));
    Vec3& origin = *reinterpret_cast<Vec3*>(light + static_cast<std::uintptr_t>(g_fields.origin));
    if (!idt::Orthonormal(axis) || !idt::Finite(origin)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("light: a view light's axis is not a rotation or its origin not a point, so it is not turned");
        return false;
    }
    out.savedAxis = axis;
    out.savedOrigin = origin;
    TurnLight(out.view, axis, origin);
    out.turnedAxis = axis;
    return true;
}

void After(std::uintptr_t light, const Mat3& savedAxis, const Vec3& savedOrigin) {
    *reinterpret_cast<Mat3*>(light + static_cast<std::uintptr_t>(g_fields.axis)) = savedAxis;
    *reinterpret_cast<Vec3*>(light + static_cast<std::uintptr_t>(g_fields.origin)) = savedOrigin;
}

// UpdateLightDef copies the light into the render world's own before it
// returns, so the game's struct goes back as it was. No C++ objects here:
// __finally cannot share a function with unwinding.
// __thiscall UpdateLightDef(handle, light), reached as __fastcall with edx unused.
using UpdateLightFn = void(__fastcall*)(void*, void*, std::int32_t, std::uintptr_t);

void CallLight(void* world, void* edx, std::int32_t handle, std::uintptr_t light, const Turned& t) {
    __try {
        reinterpret_cast<UpdateLightFn>(g_lightOriginal)(world, edx, handle, light);
    } __finally {
        After(light, t.savedAxis, t.savedOrigin);
    }
}

void __fastcall LightDetour(void* world, void* edx, std::int32_t handle, std::uintptr_t light) {
    const auto original = reinterpret_cast<UpdateLightFn>(g_lightOriginal);
    if (!g_lightArmed.load(std::memory_order_acquire)) return original(world, edx, handle, light);
    Turned t;
    if (!Before(light, t)) return original(world, edx, handle, light);
    CallLight(world, edx, handle, light, t);
    NoteTurned(t.view, handle, t.savedAxis, t.turnedAxis);
}
}  // namespace

void light::Install(const Discovery& d, double multiplier) {
    g_fields = d.light;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.updateLightDef), reinterpret_cast<void*>(&LightDetour), &g_lightOriginal, "UpdateLightDef");
    g_lightArmed.store(true, std::memory_order_release);
    log::Line("light: view lights that are not point lights turn %.2fx the head's turn (renderLight_t axis +0x%x, origin +0x%x, "
              "allowLightInViewID +0x%x, point light flag +0x%x)",
              multiplier, d.light.axis, d.light.origin, d.light.allowInView, d.light.pointLight);
}

}  // namespace uht::idtech::world
