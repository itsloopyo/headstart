// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_body.h"

#include <Windows.h>

#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


#include "cry_body_math.h"

namespace uht::crybody {
namespace {

namespace log = ::cameraunlock::logging;

// Prey's entity render takes five arguments and reads a sixth from the stack
// (prey-headtracking CryEngineCamera.cpp EntityRenderFn); all six go on.
using RenderFn = void(__fastcall*)(void* node, void* entity, void* a3, void* a4, void* a5, void* a6);
using GetWorldTmFn = float*(__fastcall*)(void* entity);

RenderFn g_render = nullptr;
std::uint32_t g_flags = 0, g_offset = 0, g_worldTmSlot = 0;
std::uint8_t g_mask = 0;
float g_nearM = 0, g_farM = 0;
view::PoseApplier* g_applier = nullptr;

std::atomic<bool> g_in{false};
SRWLOCK g_poseLock = SRWLOCK_INIT;
float g_clean[12]{}, g_tracked[12]{};

std::atomic<bool> g_turns{false};
std::atomic<int> g_said{-1};

// One edit at a time: the body is drawn in more than one pass, and a pass that
// took another's turned values for the game's own would put them back turned.
CRITICAL_SECTION g_edit;

struct Edit {
    float* offset = nullptr;
    float savedOffset[3]{};
    float* world = nullptr;
    float savedWorld[12]{};
};

// No C++ objects here: __try cannot share a function with unwinding. The
// values go back even when the render throws, or the next frame would turn
// them again.
void RenderRestoring(void* node, void* entity, void* a3, void* a4, void* a5, void* a6, Edit* e) {
    __try {
        g_render(node, entity, a3, a4, a5, a6);
    } __finally {
        std::memcpy(e->offset, e->savedOffset, sizeof(e->savedOffset));
        if (e->world) std::memcpy(e->world, e->savedWorld, sizeof(e->savedWorld));
        LeaveCriticalSection(&g_edit);
    }
}

bool Judge(float belowM) {
    const bool turns = cry::body::Turns(g_turns.load(std::memory_order_relaxed), belowM, g_nearM, g_farM);
    g_turns.store(turns, std::memory_order_relaxed);
    if (belowM > cry::body::kUnwrittenM && g_said.exchange(turns ? 1 : 0, std::memory_order_relaxed) != (turns ? 1 : 0)) {
        g_applier->ForceLocalYaw(turns);
        log::Line(turns ? "body: the camera-space body hangs %.2f m below the eye, so it turns with the head and yaw "
                          "turns about the view's own up"
                        : "body: the camera-space body hangs %.2f m below the eye, so it stays with the character and "
                          "yaw follows the yaw mode",
                  static_cast<double>(belowM));
    }
    return turns;
}

void __fastcall RenderDetour(void* node, void* entity, void* a3, void* a4, void* a5, void* a6) {
    if (!g_in.load(std::memory_order_acquire) || !node) return g_render(node, entity, a3, a4, a5, a6);
    // The render reads these itself, the flag byte first of all.
    auto* n = static_cast<std::uint8_t*>(node);
    if (!(n[g_flags] & g_mask)) return g_render(node, entity, a3, a4, a5, a6);
    float* offset = *reinterpret_cast<float**>(n + g_offset);
    if (!offset || !Judge(cry::body::Length(offset)) || !entity) return g_render(node, entity, a3, a4, a5, a6);

    float clean[12], tracked[12];
    AcquireSRWLockShared(&g_poseLock);
    std::memcpy(clean, g_clean, sizeof(clean));
    std::memcpy(tracked, g_tracked, sizeof(tracked));
    ReleaseSRWLockShared(&g_poseLock);

    EnterCriticalSection(&g_edit);
    Edit e;
    e.offset = offset;
    std::memcpy(e.savedOffset, offset, sizeof(e.savedOffset));
    cry::body::TurnOffset(clean, tracked, e.savedOffset, offset);
    const std::uintptr_t vtable = *static_cast<const std::uintptr_t*>(entity);
    e.world = reinterpret_cast<GetWorldTmFn>(*reinterpret_cast<const std::uintptr_t*>(vtable + g_worldTmSlot))(entity);
    if (e.world) {
        std::memcpy(e.savedWorld, e.world, sizeof(e.savedWorld));
        float turn[9];
        cry::body::HeadTurn(clean, tracked, turn);
        cry::body::TurnWorld(turn, e.savedWorld, e.world);
    }
    RenderRestoring(node, entity, a3, a4, a5, a6, &e);
}

}  // namespace

void Install(const cry::CameraSpaceBody& body, const cry::profile::BodyTurn& turn, view::PoseApplier& applier,
             std::uintptr_t moduleBase) {
    g_flags = body.flags;
    g_mask = body.flagMask;
    g_offset = body.offset;
    g_worldTmSlot = body.worldTmSlot;
    g_nearM = turn.nearM;
    g_farM = turn.farM;
    g_applier = &applier;
    InitializeCriticalSection(&g_edit);
    cameraunlock::hooks::InstallHookOrThrow(body.render, &RenderDetour, &g_render, "the camera-space body render");
    log::Line("body: the camera-space body turns with the head while it hangs less than %.2f m below the eye, until "
              "it is more than %.2f m below (render at RVA 0x%llx)",
              static_cast<double>(turn.nearM), static_cast<double>(turn.farM),
              static_cast<unsigned long long>(body.render - moduleBase));
}

void PoseIn(const float clean[12], const float tracked[12]) {
    AcquireSRWLockExclusive(&g_poseLock);
    std::memcpy(g_clean, clean, sizeof(g_clean));
    std::memcpy(g_tracked, tracked, sizeof(g_tracked));
    ReleaseSRWLockExclusive(&g_poseLock);
    g_in.store(true, std::memory_order_release);
}

void PoseOut() { g_in.store(false, std::memory_order_release); }

}  // namespace uht::crybody
