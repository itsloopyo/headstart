// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "strafe.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::titanium::strafe {
namespace {

namespace log = ::cameraunlock::logging;

using StepFn = void(__fastcall*)(void* action, void* edx, float dt, float target, float* out);
using LocalFn = std::uint32_t*(__cdecl*)(std::uint32_t* out);

StepFn g_step = nullptr;
found::Strafe g_strafe;
LocalFn g_local = nullptr;
std::atomic<bool> g_held{false};
bool g_installed = false;

#ifdef UHT_DEV_INPUT
std::atomic<unsigned> g_steps{0}, g_player{0};
std::atomic<ULONGLONG> g_saidAt{0};
std::atomic<float> g_lastTarget{0}, g_lastOut{0};
#endif

void __fastcall Step(void* action, void* edx, float dt, float target, float* out) {
    g_step(action, edx, dt, target, out);
#ifdef UHT_DEV_INPUT
    ++g_steps;
    const ULONGLONG now = GetTickCount64();
    if (now - g_saidAt.load() >= 2000) {
        g_saidAt = now;
        log::Line("probe: strafe: %u heading steps (%u for the player), last target %.3f, out %.3f, held %d", g_steps.exchange(0), g_player.exchange(0),
                  g_lastTarget.load(), g_lastOut.load(), static_cast<int>(g_held.load()));
    }
#endif
    if (!g_held.load(std::memory_order_relaxed)) return;
    std::uint32_t local = 0xFFFF;
    g_local(&local);
    if ((local & 0xFFFF) == 0xFFFF || *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(action) + g_strafe.handle) != local) return;
#ifdef UHT_DEV_INPUT
    ++g_player;
    g_lastTarget = target;
    g_lastOut = *out;
#endif
    *out = target;
}

}  // namespace

void Install(const found::Strafe& strafe, const found::Player& player) {
    g_strafe = strafe;
    g_local = reinterpret_cast<LocalFn>(game::At(player.local));
    void* target = reinterpret_cast<void*>(game::At(strafe.step));
    cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&Step), reinterpret_cast<void**>(&g_step), "the strafe's heading step");
    g_installed = true;
    log::Line("strafe: the firearm strafe's heading step (%p) leads through the backend", target);
}

void Hold(bool on) {
    if (!g_installed) return;
    if (g_held.exchange(on, std::memory_order_relaxed) != on)
        log::Line(on ? "strafe: first person turns the player's body to the strafe's heading at once" : "strafe: the body turns at the game's own rate");
}

}  // namespace uht::titanium::strafe
