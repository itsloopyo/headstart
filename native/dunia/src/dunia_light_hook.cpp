// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_light_hook.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/math/angle_utils.h>

#include "live_light.h"

namespace uht::dunialight {
namespace {

namespace log = ::cameraunlock::logging;

using SpawnFn = void(__fastcall*)(void* component);
using DestroyFn = void*(__fastcall*)(void* component, unsigned flags);
using SetMatrixFn = void(__fastcall*)(void* entity, const float* rows, void* extra);

// A view older than this is not the one on screen any more (a menu, a load,
// the hook not called): the beam is left where the game put it.
constexpr ULONGLONG kViewFreshMs = 200;
constexpr ULONGLONG kReportMs = 10000;

struct State {
    SpawnFn spawn = nullptr;
    DestroyFn destroy = nullptr;
    SetMatrixFn setMatrix = nullptr;
    bool installed = false;
    dunia::light::Headlight found;

    // The component, from its spawn until its destructor. Read under the
    // lock shared, cleared under it exclusive, so the handle behind it is
    // never read from a freed component.
    SRWLOCK componentLock = SRWLOCK_INIT;
    std::atomic<std::uint8_t*> component{nullptr};
    // The light entity as of the last view, compared against every entity
    // the setter is handed before anything else is read.
    std::atomic<const void*> entity{nullptr};

    std::mutex viewLock;
    float clean[3][4]{}, drawn[3][4]{};
    ULONGLONG viewStamp = 0;
    std::atomic<ULONGLONG> lastReport{0};
    log::LogLimit reports{6}, spawns{8}, strangers{4};
};

State g;

const void* LightEntity() {
    AcquireSRWLockShared(&g.componentLock);
    const void* entity = nullptr;
    const std::uint8_t* component = g.component.load(std::memory_order_acquire);
    if (component && *reinterpret_cast<const std::uintptr_t*>(component) == g.found.vtable) {
        const auto* handle = *reinterpret_cast<const std::uint8_t* const*>(component + g.found.handle);
        if (handle) entity = *reinterpret_cast<const void* const*>(handle + g.found.entity);
    }
    ReleaseSRWLockShared(&g.componentLock);
    return entity;
}

void __fastcall SpawnDetour(void* component) {
    g.spawn(component);
    if (*static_cast<const std::uintptr_t*>(component) != g.found.vtable) {
        if (const char* tail = g.strangers.Take())
            log::Line("light: a spawn through the flashlight's slot built an object with another vtable; it is not followed%s", tail);
        return;
    }
    g.component.store(static_cast<std::uint8_t*>(component), std::memory_order_release);
    if (const char* tail = g.spawns.Take()) log::Line("light: flashlight component %p%s", component, tail);
}

void* __fastcall DestroyDetour(void* component, unsigned flags) {
    AcquireSRWLockExclusive(&g.componentLock);
    std::uint8_t* expected = static_cast<std::uint8_t*>(component);
    if (g.component.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel)) g.entity.store(nullptr);
    ReleaseSRWLockExclusive(&g.componentLock);
    return g.destroy(component, flags);
}

double Degrees(const float (&a)[3][4], const float (&b)[3][4]) {
    double trace = 0;
    for (int i = 0; i < 3; ++i) trace += double(a[i][0]) * b[i][0] + double(a[i][1]) * b[i][1] + double(a[i][2]) * b[i][2];
    return std::acos(std::fmax(-1.0, std::fmin(1.0, (trace - 1.0) / 2.0))) * cameraunlock::math::kRadToDeg;
}

void __fastcall SetMatrixDetour(void* entity, const float* rows, void* extra) {
    if (!entity || entity != g.entity.load(std::memory_order_relaxed) || entity != LightEntity()) return g.setMatrix(entity, rows, extra);
    float clean[3][4], drawn[3][4];
    {
        std::lock_guard<std::mutex> hold(g.viewLock);
        if (GetTickCount64() - g.viewStamp > kViewFreshMs) return g.setMatrix(entity, rows, extra);
        std::memcpy(clean, g.clean, sizeof(clean));
        std::memcpy(drawn, g.drawn, sizeof(drawn));
    }
    float turned[4][4];
    std::memcpy(turned, rows, sizeof(turned));
    ::cameraunlock::effects::CarryTurn(turned, clean, drawn, uht::view::LightMultiplier());
    g.setMatrix(entity, &turned[0][0], extra);

    const ULONGLONG now = GetTickCount64();
    ULONGLONG last = g.lastReport.load(std::memory_order_relaxed);
    if (now - last > kReportMs && g.lastReport.compare_exchange_strong(last, now)) {
        if (const char* tail = g.reports.Take()) {
            float before[3][4], after[3][4];
            std::memcpy(before, rows, sizeof(before));
            std::memcpy(after, turned, sizeof(after));
            log::Line("light: beam turned %.1f degrees for a head turn of %.1f%s", Degrees(before, after), Degrees(clean, drawn), tail);
        }
    }
}

}  // namespace

void Install(const dunia::light::Headlight& found, double multiplier) {
    g.found = found;
    // The destructor first: once the spawn can record a component, its
    // destructor must already clear it.
    cameraunlock::hooks::InstallHookOrThrow(found.destroy, &DestroyDetour, &g.destroy, "the flashlight destructor");
    cameraunlock::hooks::InstallHookOrThrow(found.spawn, &SpawnDetour, &g.spawn, "the flashlight spawn");
    cameraunlock::hooks::InstallHookOrThrow(found.setMatrix, &SetMatrixDetour, &g.setMatrix, "the entity matrix setter");
    g.installed = true;
    log::Line("light: the flashlight turns with the head at %.2fx", multiplier);
}

void NoteView(const float (&clean)[3][4], const float (&drawn)[3][4]) {
    if (!g.installed) return;
    {
        std::lock_guard<std::mutex> hold(g.viewLock);
        std::memcpy(g.clean, clean, sizeof(g.clean));
        std::memcpy(g.drawn, drawn, sizeof(g.drawn));
        g.viewStamp = GetTickCount64();
    }
    g.entity.store(LightEntity(), std::memory_order_relaxed);
}

}  // namespace uht::dunialight
