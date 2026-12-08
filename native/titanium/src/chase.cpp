// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "chase.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::titanium::chase {
namespace {

namespace log = ::cameraunlock::logging;

using UpdateFn = void(__fastcall*)(void* camera, void* edx, void* frame, std::uint32_t message);
using LookAheadFn = void(__fastcall*)(void* camera, void* edx, void* actor);

// Far above any speed the player reaches, m/s.
constexpr float kNoWallTurn = 1e9f;

found::Chase g_c;
UpdateFn g_update = nullptr;
LookAheadFn g_lookAhead = nullptr;
std::atomic<bool> g_held{false};
bool g_installed = false;

template <class T>
T& At(void* base, std::uint32_t offset) {
    return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(base) + offset);
}

#ifdef UHT_DEV_INPUT
std::uint64_t g_saidAt = 0;
#endif

void __fastcall Update(void* camera, void* edx, void* frame, std::uint32_t message) {
#ifdef UHT_DEV_INPUT
    if (static_cast<std::uint16_t>(message) == g_c.frameMessage && GetTickCount64() - g_saidAt >= 1000) {
        g_saidAt = GetTickCount64();
        log::Line("probe: chase %p yaw +0x688 %.2f, look clock %.2f, held %d", camera, At<float>(camera, 0x688), At<float>(camera, g_c.sinceLook),
                  static_cast<int>(g_held.load()));
    }
#endif
    if (!g_held.load(std::memory_order_relaxed) || static_cast<std::uint16_t>(message) != g_c.frameMessage) {
        g_update(camera, edx, frame, message);
        return;
    }
    // Look input a moment ago keeps the swing waiting this frame; the wall
    // turn needs a speed no player has.
    At<float>(camera, g_c.sinceLook) = 0.0f;
    float* const wallSpeed = At<void*>(camera, g_c.tunables) ? &At<float>(At<void*>(camera, g_c.tunables), g_c.wallSpeed) : nullptr;
    const float was = wallSpeed ? *wallSpeed : 0.0f;
    if (wallSpeed) *wallSpeed = kNoWallTurn;
    g_update(camera, edx, frame, message);
    if (wallSpeed) *wallSpeed = was;
}

void __fastcall LookAhead(void* camera, void* edx, void* actor) {
    g_lookAhead(camera, edx, actor);
    if (!g_held.load(std::memory_order_relaxed)) return;
    At<float>(camera, g_c.aheadYaw) = 0.0f;
    At<float>(camera, g_c.aheadPitch) = 0.0f;
}

void Hook(std::uint32_t rva, void* detour, void** original, const char* what) {
    cameraunlock::hooks::InstallHookOrThrow(game::At(rva), detour, original, what);
}

}  // namespace

void Install(const found::Chase& chase) {
    g_c = chase;
    Hook(chase.update, reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&g_update), "the chase camera's update");
    Hook(chase.lookAhead, reinterpret_cast<void*>(&LookAhead), reinterpret_cast<void**>(&g_lookAhead), "the chase camera's look-ahead");
    g_installed = true;
    log::Line("chase: the chase camera's update (%p) and look-ahead (%p) lead through the backend", reinterpret_cast<void*>(game::At(chase.update)),
              reinterpret_cast<void*>(game::At(chase.lookAhead)));
}

void Hold(bool on) {
    if (!g_installed) return;
    if (g_held.exchange(on, std::memory_order_relaxed) != on)
        log::Line(on ? "chase: first person turns the camera by the mouse alone" : "chase: the camera turns as the game turns it");
}

}  // namespace uht::titanium::chase
