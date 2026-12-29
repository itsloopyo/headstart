// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_hud_projection.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


#include "cry_aim.h"
#include "cry_eyes.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::cryhudprojection {
namespace {

namespace log = ::cameraunlock::logging;

using ProjectFn = bool(__fastcall*)(void* renderer, float x, float y, float z, float* sx, float* sy, float* sz);

// The renderer is looked for this often until it is hooked: it is made once,
// early in the game's start.
constexpr unsigned kLookEveryFrames = 30;
// A frame older than this is not taken for the next one's view: Render has
// stopped running.
constexpr ULONGLONG kFreshMs = 250;

const cameraunlock::memory::ProcessMemory g_mem;
std::uintptr_t g_base = 0;
cry::HudProjection g_projection;
std::vector<std::uintptr_t> g_returns;  // sorted, absolute
std::uint32_t g_cameraOffset = 0;
unsigned g_frame = 0;
bool g_hooked = false;
std::uintptr_t g_refused = 0;  // the last function at the slot that is not one discovery read
bool g_otherSystem = false;    // said once: the system global holds another object than Render's

ProjectFn g_project = nullptr;
std::atomic<bool> g_poseIn{false};
// The thread Render runs on: PutPose and Restore write the view camera there, so
// a call from it never sees the camera half written or the pose going in.
std::atomic<DWORD> g_renderThread{0};

std::mutex g_lock;
float g_lastClean[12]{}, g_lastTracked[12]{};
float g_lastScale = 1;
ULONGLONG g_lastAt = 0;

bool __fastcall ProjectDetour(void* renderer, float x, float y, float z, float* sx, float* sy, float* sz) {
    const auto from = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (g_poseIn.load(std::memory_order_acquire) || !std::binary_search(g_returns.begin(), g_returns.end(), from))
        return g_project(renderer, x, y, z, sx, sy, sz);
    if (GetCurrentThreadId() != g_renderThread.load(std::memory_order_relaxed)) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            log::Line("hud: the HUD's world projection returning to RVA 0x%llx ran on thread %lu, not Render's; it is left "
                      "on the game's own view",
                      static_cast<unsigned long long>(from - g_base), GetCurrentThreadId());
        return g_project(renderer, x, y, z, sx, sy, sz);
    }
    const float point[3] = {x, y, z};
    float carried[3];
    const std::uintptr_t system = g_mem.Ptr(g_base + g_projection.system);
    if (cryeyes::ThroughPanel(reinterpret_cast<const float*>(system + g_cameraOffset), point, carried))
        return g_project(renderer, carried[0], carried[1], carried[2], sx, sy, sz);
    float lastClean[12], lastTracked[12], scale = 1;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!g_lastAt || GetTickCount64() - g_lastAt > kFreshMs) return g_project(renderer, x, y, z, sx, sy, sz);
        std::memcpy(lastClean, g_lastClean, sizeof(lastClean));
        std::memcpy(lastTracked, g_lastTracked, sizeof(lastTracked));
        scale = g_lastScale;
    }
    float now[12];
    std::memcpy(now, reinterpret_cast<const void*>(system + g_cameraOffset), sizeof(now));
    cry::aim::IntoDrawnView(now, lastClean, lastTracked, point, carried, scale);
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
        log::Line("hud: the HUD's world projection returning to RVA 0x%llx was first answered through the drawn view",
                  static_cast<unsigned long long>(from - g_base));
    return g_project(renderer, carried[0], carried[1], carried[2], sx, sy, sz);
}

void Look(void* system) {
    if (const std::uintptr_t held = g_mem.Ptr(g_base + g_projection.system); held != reinterpret_cast<std::uintptr_t>(system)) {
        if (!g_otherSystem)
            log::Line("hud: the global at RVA 0x%x holds %p, not the ISystem Render runs on (%p); the HUD's world "
                      "projection waits for it",
                      g_projection.system, reinterpret_cast<void*>(held), system);
        g_otherSystem = true;
        return;
    }
    const std::uintptr_t renderer = g_mem.Ptr(g_base + g_projection.renderer);
    const std::uintptr_t vtable = renderer ? g_mem.Ptr(renderer) : 0;
    const std::uintptr_t fn = vtable ? g_mem.Ptr(vtable + g_projection.slot) : 0;
    if (!fn) return;
    const auto rva = static_cast<std::uint32_t>(fn - g_base);
    if (std::find(g_projection.projectors.begin(), g_projection.projectors.end(), rva) == g_projection.projectors.end()) {
        if (fn != g_refused)
            log::Line("hud: the renderer's vtable +0x%x is the function at %p, not one discovery read as projecting "
                      "through the view camera; the HUD's world projection is left to the game",
                      g_projection.slot, reinterpret_cast<void*>(fn));
        g_refused = fn;
        return;
    }
    // Reached from inside the game's Render, which a throw must not unwind through.
    g_hooked = true;
    try {
        cameraunlock::hooks::InstallHookOrThrow(fn, &ProjectDetour, &g_project, "the renderer's ProjectToScreen");
    } catch (const std::runtime_error& e) {
        log::Line("hud: the HUD's world projection is left to the game for the rest of the session: %s", e.what());
        return;
    }
    log::Line("hud: detoured the renderer's ProjectToScreen at RVA 0x%x; the HUD's %zu call(s) of it place over the drawn "
              "view",
              rva, g_returns.size());
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cry::HudProjection& projection, std::uint32_t cameraOffset) {
    g_base = moduleBase;
    g_projection = projection;
    g_cameraOffset = cameraOffset;
    for (const std::uint32_t r : projection.returns) g_returns.push_back(moduleBase + r);
    std::sort(g_returns.begin(), g_returns.end());
    log::Line("hud: what the HUD places over the world is placed over the drawn view, once the renderer is up");
}

void Update(void* system, const float clean[12], const float* tracked, float scale) {
    g_renderThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    if (!g_hooked && g_frame++ % kLookEveryFrames == 0) Look(system);
    std::lock_guard<std::mutex> hold(g_lock);
    if (!tracked) {
        g_lastAt = 0;
        return;
    }
    std::memcpy(g_lastClean, clean, sizeof(g_lastClean));
    std::memcpy(g_lastTracked, tracked, sizeof(g_lastTracked));
    g_lastScale = scale;
    g_lastAt = GetTickCount64();
}

void PoseIn(bool in) { g_poseIn.store(in, std::memory_order_release); }

}  // namespace uht::cryhudprojection
