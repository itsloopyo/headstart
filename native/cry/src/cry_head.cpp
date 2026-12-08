// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_head.h"

#include <Windows.h>

#include <atomic>
#include <mutex>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


#include <cameraunlock/memory/process_memory.h>

namespace uht::cryhead {
namespace {

namespace log = ::cameraunlock::logging;

using PrepareFn = bool(__fastcall*)(void* blender, void* params);
using SetTargetFn = void(__fastcall*)(void* blender, const float* target);

// The blender is looked up again this often: it changes only when the player's
// character is made again (a level load).
constexpr unsigned kRefreshFrames = 30;
// A target older than this is the game's again: the pose is held, or frames stopped.
constexpr ULONGLONG kFreshMs = 250;

const cameraunlock::memory::ProcessMemory g_mem;
std::uintptr_t g_base = 0;
cameraunlock::memory::ModuleMap g_module;
cry::LookIk g_look;
float g_distance = 5.0f;
unsigned g_frame = 0;

PrepareFn g_prepare = nullptr;
bool g_hooked = false;
std::atomic<std::uintptr_t> g_blender{0};

std::mutex g_lock;
float g_target[3]{};
ULONGLONG g_targetAt = 0;
std::uintptr_t g_strange = 0;  // the last object refused as not a look blender

bool __fastcall PrepareDetour(void* blender, void* params) {
    if (reinterpret_cast<std::uintptr_t>(blender) == g_blender.load(std::memory_order_acquire)) {
        float target[3];
        bool fresh = false;
        {
            std::lock_guard<std::mutex> hold(g_lock);
            fresh = g_targetAt && GetTickCount64() - g_targetAt <= kFreshMs;
            std::memcpy(target, g_target, sizeof(target));
        }
        if (fresh) reinterpret_cast<SetTargetFn>(g_base + g_look.setTarget)(blender, target);
    }
    return g_prepare(blender, params);
}

bool IsLookBlender(std::uintptr_t object) {
    const std::uintptr_t vtable = g_mem.Ptr(object);
    return vtable && g_mem.Ptr(vtable + g_look.prepareSlot) == g_base + g_look.prepare &&
           g_mem.Ptr(vtable + g_look.setTargetSlot) == g_base + g_look.setTarget;
}

void Refresh() {
    std::uintptr_t blender = cry::value::Object(g_mem, g_base, g_module, g_look.chain);
    if (blender && !IsLookBlender(blender)) {
        if (blender != g_strange)
            log::Line("head: the object at %p where the look blender is kept is not a CPoseBlenderLook; the head is left "
                      "to the game",
                      reinterpret_cast<void*>(blender));
        g_strange = blender;
        blender = 0;
    }
    if (blender != g_blender.load(std::memory_order_relaxed)) {
        g_blender.store(blender, std::memory_order_release);
        if (blender) log::Line("head: the player's look blender is at %p", reinterpret_cast<void*>(blender));
        else log::Line("head: no player look blender");
    }
    if (!blender || g_hooked) return;
    // Reached from inside the game's Render, which a throw must not unwind through.
    g_hooked = true;
    try {
        cameraunlock::hooks::InstallHookOrThrow(g_base + g_look.prepare, &PrepareDetour, &g_prepare, "the look blender's Prepare");
    } catch (const std::runtime_error& e) {
        log::Line("head: off for the rest of the session, the head is left to the game: %s", e.what());
        return;
    }
    log::Line("head: detoured the look blender's Prepare at RVA 0x%x; the head looks where the tracked view does",
              g_look.prepare);
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cameraunlock::memory::ModuleMap& module, const cry::LookIk& look, float distanceM) {
    g_base = moduleBase;
    g_module = module;
    g_look = look;
    g_distance = distanceM;
    log::Line("head: the player's head follows the tracked view through look IK, at a target %.1f m out", distanceM);
}

void Update(const float clean[12], const float* tracked) {
    if (g_frame++ % kRefreshFrames == 0) Refresh();
    if (!tracked) return;
    std::lock_guard<std::mutex> hold(g_lock);
    for (int i = 0; i < 3; ++i) g_target[i] = clean[i * 4 + 3] + tracked[i * 4 + 1] * g_distance;
    g_targetAt = GetTickCount64();
}

}  // namespace uht::cryhead
