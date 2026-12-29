// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hook.h"

#include <Windows.h>
#include <intrin.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "basis.h"
#include "camera_contract.h"
#include "eyes.h"
#include "game_memory.h"
#include "hooking.h"
#include "pose_applier.h"
#include "wwise.h"

namespace uht::saber::gs {
namespace {

namespace log = cameraunlock::logging;

using SetTransformFn = void(__fastcall*)(void* camera, const float* position, const float* up, const float* right,
                                         const float* forward);
using SetStateFn = int(__fastcall*)(std::uint32_t group, std::uint32_t state);

constexpr char kSetStateExport[] = "?SetState@SoundEngine@AK@@YA?AW4AKRESULT@@KK@Z";

struct State {
    DiscoveryResult found;
    std::uintptr_t base = 0;
    std::uintptr_t returnA = 0, returnB = 0;
    profile::Profile profile;
    std::uint32_t menuGroup = 0, menuClosed = 0;
    std::optional<view::PoseApplier> applier;
};
State g;
std::mutex g_lock;  // the camera system runs on the engine's job threads
SetTransformFn g_setTransform = nullptr;
SetStateFn g_setState = nullptr;
std::atomic<std::uint32_t> g_menuState{0};
std::atomic<bool> g_menuStateKnown{false};
std::mutex g_cleanLock;
std::optional<basis::Basis> g_clean;
ULONGLONG g_cleanAt = 0;
std::array<std::uint8_t, 0x40> g_placed{};  // the player's camera as it was last put for a headset: its axes and its place

int __fastcall SetStateDetour(std::uint32_t group, std::uint32_t state) {
    if (group == g.menuGroup) {
        g_menuState.store(state, std::memory_order_relaxed);
        g_menuStateKnown.store(true, std::memory_order_relaxed);
    }
    return g_setState(group, state);
}

std::string HeldBy() {
    if (g.profile.gates.menu) {
        if (!g.profile.menuSound) return "the menu gate is on and the profile names no [menu_sound]";
        if (!g_menuStateKnown.load(std::memory_order_relaxed)) return "menu state not yet heard";
        if (g_menuState.load(std::memory_order_relaxed) != g.menuClosed) return "menu open";
    }
    if (g.profile.gates.loading) {
        std::uintptr_t screen = 0;
        if (!ReadGameValue(g.base + g.found.offsets.loading_screen_global_rva, screen)) return "loading screen unreadable";
        if (screen) return "loading";
    }
    return {};
}

// The camera's horizontal FOV in degrees, once its aspect agrees with the two
// angles; nothing when the object does not read as a live camera.
std::optional<float> HorizontalFov(void* camera) {
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    float h = 0, v = 0, aspect = 0;
    // Discovery puts the three fields inside camera_size, 4-byte aligned (RequireField), so with
    // the whole object readable they are read in place, under a fault guard, with no system call each.
    namespace mem = cameraunlock::memory;
    if (at % alignof(float) != 0 || !mem::RangeReadable(at, g.found.camera_size) || !mem::SafeRead(at + g.found.offsets.camera_horizontal_fov, h) ||
        !mem::SafeRead(at + g.found.offsets.camera_vertical_fov, v) || !mem::SafeRead(at + g.found.camera_aspect, aspect))
        return std::nullopt;
    if (!(h > 1.0f && h < 141.0f && v > 1.0f && v < 141.0f && std::isfinite(aspect))) return std::nullopt;
    const float measured = std::tan(h * kHalfDegreeInRadians) / std::tan(v * kHalfDegreeInRadians);
    if (std::fabs(aspect * measured - 1.0f) >= 0.002f) return std::nullopt;
    return h;
}

void LogUnreadable(void* camera) {
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    if (last && now - last < 2000) return;
    last = now;
    log::Line("view: camera 0x%p failed its object and FOV check, so this frame keeps the clean view", camera);
}

void __fastcall SetTransformDetour(void* camera, const float* position, const float* up, const float* right,
                                   const float* forward) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (caller != g.returnA && caller != g.returnB) return g_setTransform(camera, position, up, right, forward);

    const std::lock_guard<std::mutex> guard(g_lock);
    const std::optional<float> fov = HorizontalFov(camera);
    if (!fov || !cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(position), 12) ||
        !cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(up), 12) ||
        !cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(right), 12) ||
        !cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(forward), 12)) {
        LogUnreadable(camera);
        return g_setTransform(camera, position, up, right, forward);
    }

    basis::Basis clean{};
    for (int k = 0; k < 3; ++k) {
        clean.right[k] = right[k], clean.up[k] = up[k], clean.forward[k] = forward[k], clean.eye[k] = position[k];
    }
    {
        const std::lock_guard<std::mutex> hold(g_cleanLock);
        g_clean = clean, g_cleanAt = GetTickCount64();
    }
    if (const std::optional<basis::Basis> head = eyes::HeadFrom(clean)) {
        Place(camera, *head);
        const std::lock_guard<std::mutex> hold(g_cleanLock);
        return void(std::memcpy(g_placed.data(), camera, g_placed.size()));
    }
    basis::Neutral n = basis::ToNeutral(clean);
    g.applier->Compute(reinterpret_cast<std::uintptr_t>(camera), n.location, n.rotation, *fov,
                       HeldBy, {});
    const basis::Basis tracked = basis::FromNeutral(n.location, n.rotation, n.mirror);
    g_setTransform(camera, tracked.eye, tracked.up, tracked.right, tracked.forward);
}

}  // namespace

std::optional<Live> LiveView() {
    // The camera system sets the camera in every frame that has one.
    constexpr ULONGLONG kStaleMs = 500;
    if (!HeldBy().empty()) return std::nullopt;
    const std::lock_guard<std::mutex> hold(g_cleanLock);
    if (!g_clean || GetTickCount64() - g_cleanAt > kStaleMs) return std::nullopt;
    return Live{*g_clean};
}

bool IsPlayers(const void* camera) {
    const std::lock_guard<std::mutex> hold(g_cleanLock);
    return std::memcmp(g_placed.data(), camera, g_placed.size()) == 0;
}

void Place(void* camera, const basis::Basis& at) { g_setTransform(camera, at.eye, at.up, at.right, at.forward); }

void Install(const DiscoveryResult& found, std::uintptr_t moduleBase, const profile::Profile& profile,
             view::Trackers& trackers) {
    g.found = found;
    g.base = moduleBase;
    g.returnA = moduleBase + found.offsets.camera_system_return_a_rva;
    g.returnB = moduleBase + found.offsets.camera_system_return_b_rva;
    g.profile = profile;
    g.applier.emplace(trackers.Of(0));
    g.applier->SetZoomCompensation(profile.zoom.enabled);
    g.applier->SetHorizonLean(profile.position.horizon);

    cameraunlock::hooks::InitializeHooksOrThrow();

    if (profile.gates.menu && profile.menuSound) {
        g.menuGroup = WwiseShortId(profile.menuSound->group.c_str());
        g.menuClosed = WwiseShortId(profile.menuSound->closed.c_str());
        void* setState = reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(moduleBase), kSetStateExport));
        if (!setState) throw std::runtime_error(std::string("the game exports no ") + kSetStateExport + " for the menu gate");
        cameraunlock::hooks::ScopedHook hook;
        CreateHook(hook, setState, reinterpret_cast<void*>(&SetStateDetour), reinterpret_cast<void**>(&g_setState),
                   "AK::SoundEngine::SetState");
        hook.Release();
        log::Line("gates: menu while sound state %s is not %s (%08X / %08X)", profile.menuSound->group.c_str(),
                  profile.menuSound->closed.c_str(), g.menuGroup, g.menuClosed);
    }
    void* target = reinterpret_cast<void*>(moduleBase + found.offsets.camera_set_transform_rva);
    cameraunlock::hooks::ScopedHook hook;
    CreateHook(hook, target, reinterpret_cast<void*>(&SetTransformDetour), reinterpret_cast<void**>(&g_setTransform),
               "Camera::SetTransform");
    hook.Release();
    log::Line("view: hooked Camera::SetTransform at RVA 0x%x, composed only on returns to RVA 0x%x / 0x%x",
              found.offsets.camera_set_transform_rva, found.offsets.camera_system_return_a_rva,
              found.offsets.camera_system_return_b_rva);
}

}  // namespace uht::saber::gs
