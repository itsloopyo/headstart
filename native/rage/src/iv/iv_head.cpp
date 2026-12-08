// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_head.h"

#include <Windows.h>

#include <cstring>
#include <optional>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "camera_matrix.h"
#include "head_turn.h"
#include "iv_game.h"
#include "iv_view.h"

namespace uht::rage::iv::head {
namespace {

namespace log = ::cameraunlock::logging;

using CameraLook = void(__fastcall*)(void* camera, void* edx, std::uint32_t a, std::uint32_t b, std::uint32_t c);
using LookAt = void(__fastcall*)(void* ik, void* edx, const char* name, std::uint32_t hash, void* entity, int ms, int bone,
                                 const float* at, std::uint32_t flags, int blendInMs, int blendOutMs, int priority);
using AbortLookAt = void(__fastcall*)(void* ik, void* edx, int blendOutMs, std::uint32_t hash);
// The game's own look call's pushes in 1.2.0.59 (RVA 0x61f512 to 0x61f556):
// priority 1, blend out 250 ms, blend in 500 ms, flags 0, any bone, 2000 ms,
// no entity. Its abort blends out over the same 250 ms (0x61f59f).
constexpr int kPriority = 1;
constexpr int kBlendOutMs = 250;
constexpr int kBlendInMs = 500;
constexpr std::uint32_t kFlags = 0;
constexpr int kAnyBone = -1;
constexpr int kLastsMs = 2000;

// What one run of the camera's head look did with the camera's look id.
struct Call {
    bool want = false;
    const float* at = nullptr;  // four floats on a 16-byte boundary, as the ped head look passes its point
    bool looked = false;
    bool aborted = false;
};
thread_local Call* t_call = nullptr;

struct State {
    HeadLook look;
    std::uintptr_t playerPed = 0;
    CameraLook original = nullptr;
    LookAt lookAt = nullptr;
    AbortLookAt abort = nullptr;
    bool looking = false;
    bool gameEnded = false;
};
State* g = nullptr;

std::uint32_t LookId() {
    std::uint32_t hash;
    std::memcpy(&hash, reinterpret_cast<const void*>(g->look.hash), 4);
    return hash;
}

void __fastcall LookDetour(void* ik, void* edx, const char* name, std::uint32_t hash, void* entity, int ms, int bone,
                           const float* at, std::uint32_t flags, int blendInMs, int blendOutMs, int priority) {
    if (t_call && hash == LookId()) {
        t_call->looked = true;
        if (t_call->want) at = t_call->at;
    }
    g->lookAt(ik, edx, name, hash, entity, ms, bone, at, flags, blendInMs, blendOutMs, priority);
}

void __fastcall AbortDetour(void* ik, void* edx, int blendOutMs, std::uint32_t hash) {
    if (t_call && hash == LookId()) t_call->aborted = true;
    g->abort(ik, edx, blendOutMs, hash);
}

void __fastcall Detour(void* camera, void* edx, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    const std::optional<Frame> f = view::LastFrame();
    const bool fresh = f && Fresh(*f, GetTickCount64());
    const double turn = fresh ? TurnDeg(f->clean, f->drawn) : 0.0;
    void* ped = PlayerPed(g->playerPed);
    void* followed;
    std::memcpy(&followed, static_cast<const std::uint8_t*>(camera) + g->look.target, sizeof(followed));
    alignas(16) float at[4] = {};
    Call call;
    call.at = at;
    call.want = fresh && ped && followed == ped && turn >= HeadLookThresholdDeg(g->looking);
    if (call.want) HeadLookPoint(*f, at);
    Call* const outer = t_call;
    t_call = &call;
    g->original(camera, edx, a, b, c);
    t_call = outer;
    // A look the game ends stays ended until the game asks for one again or
    // the view comes back.
    const bool ended = call.want && !call.looked && (call.aborted || g->gameEnded);
    if (ended != g->gameEnded) {
        g->gameEnded = ended;
        log::Line(ended ? "head: the follow camera ended its head look, so the head is left to the game"
                        : "head: the follow camera's head look is open again");
    }
    void* ik = ped ? static_cast<std::uint8_t*>(ped) + g->look.ik : nullptr;
    if (call.want && !call.looked && !ended)
        g->lookAt(ik, nullptr, reinterpret_cast<const char*>(g->look.name), LookId(), nullptr, kLastsMs, kAnyBone, call.at,
                  kFlags, kBlendInMs, kBlendOutMs, kPriority);
    if (!call.want && g->looking && !call.looked && !call.aborted && ik) g->abort(ik, nullptr, kBlendOutMs, LookId());
    if (call.want != g->looking) {
        g->looking = call.want;
        if (call.want) log::Line("head: the player's head looks along the drawn view (turned %.1f deg)", turn);
        else log::Line("head: back to the follow camera's own head look");
    }
}

using PedUpdate = void(__fastcall*)(void* ped, void* edx);
using PedLookAt = void(__fastcall*)(void* ik, void* edx, const char* name, std::uint32_t id, void* entity, int ms, int bone,
                                    const float* at, std::uint32_t flags, int blendInMs, int blendOutMs, int priority,
                                    std::uint32_t chance, std::uint32_t flag, int arg);
// Above the ped head look's own priority 0 (its pushes at RVA 0x1a4fb7 in the
// Steam exe of 2026-11-11). A chance of 0 skips the roll a nonzero one makes
// before looking (RVA 0x5d0876 on), and flag 0 leaves arg unread.
constexpr int kPedPriority = 1;
constexpr int kPedLastsMs = 250;
constexpr int kPedBlendMs = 250;

struct PedState {
    PedLook look;
    std::uintptr_t playerPed = 0;
    PedUpdate original = nullptr;
    PedLookAt lookAt = nullptr;
    bool looking = false;
    bool toldPlayer = false;
};
PedState* g_ped = nullptr;

void __fastcall PedDetour(void* ped, void* edx) {
    g_ped->original(ped, edx);
    if (ped != PlayerPed(g_ped->playerPed)) return;
    if (!g_ped->toldPlayer) {
        g_ped->toldPlayer = true;
        log::Line("head: the ped head look runs for the player (thread %lu)", GetCurrentThreadId());
    }
    const std::optional<Frame> f = view::LastFrame();
    const bool fresh = f && Fresh(*f, GetTickCount64());
    const double turn = fresh ? TurnDeg(f->clean, f->drawn) : 0.0;
    const bool want = fresh && turn >= HeadLookThresholdDeg(g_ped->looking);
    if (want) {
        alignas(16) float at[4] = {};
        HeadLookPoint(*f, at);
        g_ped->lookAt(static_cast<std::uint8_t*>(ped) + g_ped->look.ik, nullptr, reinterpret_cast<const char*>(g_ped->look.name),
                      0, nullptr, kPedLastsMs, kAnyBone, at, kFlags, kPedBlendMs, kPedBlendMs, kPedPriority, 0, 0, -1);
    }
    if (want != g_ped->looking) {
        g_ped->looking = want;
        if (want) log::Line("head: the player's head looks along the drawn view (turned %.1f deg)", turn);
        else log::Line("head: the player's head is the game's again");
    }
}

}  // namespace

void InstallPed(const PedLook& look, std::uintptr_t playerPed) {
    g_ped = new PedState();
    g_ped->look = look;
    g_ped->playerPed = playerPed;
    g_ped->lookAt = reinterpret_cast<PedLookAt>(look.look);
    cameraunlock::hooks::InstallHookOrThrow(look.function, reinterpret_cast<void*>(&PedDetour), reinterpret_cast<void**>(&g_ped->original),
                                            "the ped head look");
}

void Install(const HeadLook& look, std::uintptr_t playerPed) {
    g = new State();
    g->look = look;
    g->playerPed = playerPed;
    cameraunlock::hooks::InstallHookOrThrow(look.look, reinterpret_cast<void*>(&LookDetour), reinterpret_cast<void**>(&g->lookAt), "the IK manager's look");
    cameraunlock::hooks::InstallHookOrThrow(look.abort, reinterpret_cast<void*>(&AbortDetour), reinterpret_cast<void**>(&g->abort),
                                            "the IK manager's look abort");
    cameraunlock::hooks::InstallHookOrThrow(look.function, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original),
                                            "the follow camera's head look");
}

}  // namespace uht::rage::iv::head
