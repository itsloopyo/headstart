// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_pawn_camera.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>


namespace uht::duniapawn {

#if !defined(_WIN64)
namespace {

namespace log = ::cameraunlock::logging;

// Calls `fn` with `arg` in eax and ecx both, for a getter Far Cry 3's own
// FC3.dll hands its argument in eax (whole-program optimisation's own
// convention); the registers a cdecl caller keeps are kept here too, in case
// that convention does not.
__declspec(naked) std::uintptr_t __cdecl CallWithEax(std::uintptr_t /*fn*/, std::uintptr_t /*arg*/) {
    __asm {
        push ebx
        push esi
        push edi
        push ebp
        mov eax, [esp + 24]
        mov ecx, eax
        call dword ptr [esp + 20]
        pop ebp
        pop edi
        pop esi
        pop ebx
        ret
    }
}

// thiscall (this, float dt, dword), ret 8, `this` the component or its second
// interface; what it leaves in eax is handed back as it was.
using UpdateFn = std::uintptr_t(__fastcall*)(void* self, void* edx, float dt, std::uint32_t extra);
// thiscall (component) -> the pawn, 0 for none. The game's own getter takes a
// reference on the pawn's handle for the call and gives it back.
using PawnFn = std::uintptr_t(__thiscall*)(void* component);

// The camera not updated on a pawn for this long: not in play.
constexpr ULONGLONG kPlayingMs = 500;
// How many different camera components are named in the log.
constexpr int kLogged = 4;

struct State {
    UpdateFn update = nullptr;
    PawnFn pawn = nullptr;
    bool pawnInEax = false;    // the getter takes the component in eax
    std::uint32_t adjust = 0;  // the component is `this` less this many bytes
    std::atomic<ULONGLONG> at{0};
    std::atomic<std::uintptr_t> lastPawn{0};  // at its last update
    bool sights = false;
    std::uint32_t holder = 0, offset = 0, sightsAt = 0;
    std::uint8_t sightsMask = 0;
    std::atomic<bool> sightsUp{false};
    log::LogLimit sightsLogs{16};
    std::mutex seenLock;
    void* seen[kLogged] = {};
    int seenCount = 0;
    // Set once kLogged are named: the update, every frame, then takes no lock.
    std::atomic<bool> seenFull{false};
};

State g;

std::uintptr_t PawnOf(void* component) {
    if (g.pawnInEax) return CallWithEax(reinterpret_cast<std::uintptr_t>(g.pawn), reinterpret_cast<std::uintptr_t>(component));
    return g.pawn(component);
}

void NoteSeen(void* component, std::uintptr_t pawn) {
    if (g.seenFull.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> hold(g.seenLock);
    if (g.seenCount >= kLogged) return;
    for (int i = 0; i < g.seenCount; ++i)
        if (g.seen[i] == component) return;
    g.seen[g.seenCount++] = component;
    if (g.seenCount == kLogged) g.seenFull.store(true, std::memory_order_relaxed);
    log::Line("pawn camera: camera %p updates on pawn %p (%d seen%s)", component, reinterpret_cast<void*>(pawn), g.seenCount,
              g.seenCount == kLogged ? ", no more are logged" : "");
}

std::uintptr_t __fastcall UpdateDetour(void* self, void* edx, float dt, std::uint32_t extra) {
    const std::uintptr_t r = g.update(self, edx, dt, extra);
    void* component = static_cast<std::uint8_t*>(self) - g.adjust;
    if (const std::uintptr_t pawn = PawnOf(component)) {
        if (g.sights) {
            // The block, as the accessor the pick calls makes it, read with no
            // weapon in hand too: the object that holds it may then be missing.
            const std::uintptr_t holder = *reinterpret_cast<const std::uint32_t*>(pawn + g.holder);
            const bool up = holder && (reinterpret_cast<const std::uint8_t*>(holder + g.offset)[g.sightsAt] & g.sightsMask) != 0;
            if (g.sightsUp.exchange(up) != up) {
                if (const char* tail = g.sightsLogs.Take()) log::Line("ads: the sights are %s%s", up ? "up" : "down", tail);
            }
        }
        g.lastPawn.store(pawn, std::memory_order_relaxed);
        g.at.store(GetTickCount64(), std::memory_order_relaxed);
        NoteSeen(component, pawn);
    } else {
        g.lastPawn.store(0, std::memory_order_relaxed);
    }
    return r;
}

}  // namespace

void InstallX86(const dunia::pawn::CameraX86& camera, bool sights) {
    if (sights && !camera.sights) throw std::runtime_error("the sights are to be read, and the camera tests no sights bit");
    g.pawn = reinterpret_cast<PawnFn>(camera.pawn);
    g.pawnInEax = camera.pawnInEax;
    g.adjust = camera.adjust;
    if (sights) {
        g.sights = true;
        g.holder = camera.sights->holder;
        g.offset = camera.sights->offset;
        g.sightsAt = camera.sights->at;
        g.sightsMask = camera.sights->mask;
    }
    cameraunlock::hooks::InstallHookOrThrow(camera.update, &UpdateDetour, &g.update, "the player's camera update");
    log::Line("pawn camera: the player's camera update is watched for whether the player is in play");
    if (sights)
        log::Line("ads: mask 0x%x of byte +0x%x of the pawn's block is read after each camera update", camera.sights->mask, camera.sights->at);
}

bool PlayerCameraUpdating() { return GetTickCount64() - g.at.load(std::memory_order_relaxed) <= kPlayingMs; }

// The pawn is the game's, taken without its reference: handed on only while
// the camera has asked for it within a few frames, so one freed as a level
// ends or the player dies is not read for long after.
constexpr ULONGLONG kPawnFreshMs = 100;

std::uintptr_t PlayerPawn() {
    return GetTickCount64() - g.at.load(std::memory_order_relaxed) <= kPawnFreshMs ? g.lastPawn.load(std::memory_order_relaxed) : 0;
}

bool SightsUp() { return g.sightsUp.load(std::memory_order_relaxed) && PlayerCameraUpdating(); }

namespace {

// thiscall (this, out), ret 4; what it leaves in eax is handed back as it was.
using QueryFn = std::uintptr_t(__fastcall*)(void* self, void* edx, void* out);
QueryFn g_query = nullptr;
std::atomic<ULONGLONG> g_singleAt{0};

std::uintptr_t __fastcall QueryDetour(void* self, void* edx, void* out) {
    g_singleAt.store(GetTickCount64(), std::memory_order_relaxed);
    return g_query(self, edx, out);
}

}  // namespace

void InstallSinglePlayerX86(const dunia::pawn::SingleX86& single) {
    cameraunlock::hooks::InstallHookOrThrow(single.query, &QueryDetour, &g_query, "the single-player state's query");
    log::Line("single player: the single-player game state is watched for whether a story game is in progress");
}

bool SinglePlayerRunning() { return GetTickCount64() - g_singleAt.load(std::memory_order_relaxed) <= kPlayingMs; }
#endif

}  // namespace uht::duniapawn
