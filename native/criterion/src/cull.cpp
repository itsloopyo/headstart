// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cull.h"

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "cull_recipes.h"
#include "frustum.h"

namespace uht::criterion::cull {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

// The drawn view as the render thread last published it.
std::mutex g_lock;
bool g_on = false;
float g_h[16] = {};
double g_a = 0, g_b = 0;

double g_widenDeg = 0;
void* g_original = nullptr;
std::atomic<bool> g_logged{false};
#ifdef UHT_DEV_INPUT
std::atomic<bool> g_enabled{true};
std::atomic<unsigned> g_moved{0};
#endif

// The record handed on in place of the game's: its matrix, then its planes,
// where the function reads them (the matrix with movaps, so 16-byte aligned).
// The function reads nothing else of the record.
struct Record {
    float matrix[frustum::kMatrixFloats];
    float planes[frustum::kPlaneFloats];
};
static_assert(offsetof(Record, planes) == 0x40, "the function reads the planes 0x40 past the matrix's start in the game's record");
// Aligned by hand rather than with alignas, which a DLL's thread-local data
// is not certain to honour.
thread_local unsigned char t_space[sizeof(Record) + 15];

Record& ThreadRecord() {
    const auto at = (reinterpret_cast<std::uintptr_t>(t_space) + 15) & ~static_cast<std::uintptr_t>(15);
    return *reinterpret_cast<Record*>(at);
}

// The drawn view the render thread last published; false when the game's
// view is to be culled as it is.
bool Published(float h[16], double& a, double& b) {
#ifdef UHT_DEV_INPUT
    if (!g_enabled.load(std::memory_order_relaxed)) return false;
#endif
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_on) return false;
    std::memcpy(h, g_h, sizeof g_h);
    a = g_a;
    b = g_b;
    return true;
}

// The game's record (matrix, planes) moved onto the drawn view, or null to
// hand on the game's own.
extern "C" const Record* __cdecl OntoDrawn(const float* matrix, const float* planes) {
    float h[16];
    double a, b;
    if (!Published(h, a, b)) return nullptr;
    double sx = 0, sy = 0;
    if (!frustum::IsMainView(matrix, a, b, sx, sy)) return nullptr;
    Record& record = ThreadRecord();
    if (!frustum::OntoDrawnView(matrix, planes, sx, sy, h, g_widenDeg, record.matrix, record.planes)) return nullptr;
#ifdef UHT_DEV_INPUT
    g_moved.fetch_add(1, std::memory_order_relaxed);
#endif
    if (!g_logged.exchange(true))
        log::Line("cull: the main view's frustum test follows the drawn view (thread %lu), its sides opened by %.1f degrees",
                  GetCurrentThreadId(), g_widenDeg);
    return &record;
}

// The frustum record function takes the record's planes in ECX and its matrix
// in EDI, and three arguments on the stack it pops itself (ret 12); its
// caller walks its records on with EDI after the call. So the detour calls it
// with ECX and EDI on a moved record and gives the caller its EDI back.
__declspec(naked) void Detour() {
    __asm {
        push ecx
        push edi
        push ecx
        push edi
        call OntoDrawn
        add esp, 8
        test eax, eax
        jz as_is
        // [esp] the caller's edi, [esp + 4] its ecx, [esp + 8] the return
        // address, the three arguments from [esp + 12].
        mov edi, eax
        lea ecx, [eax + 0x40]
        push dword ptr [esp + 20]
        push dword ptr [esp + 20]
        push dword ptr [esp + 20]
        call dword ptr [g_original]
        pop edi
        pop ecx
        ret 12
    as_is:
        pop edi
        pop ecx
        jmp dword ptr [g_original]
    }
}

// The render list hands its view-projection (row-vector, world to clip, on
// its stack) to the function that fills its camera constants, which copies
// it by value; after the call the render list reads the stack copy again
// (Steam build 3645: it copies it into constant slot 3 at 0x786990, and also
// passes it to the world draw and the prop draw). With that copy on the drawn view the beach's palms, huts, lifeguard
// towers and railings that were missing at head yaw 90 were drawn (rig runs
// 2026-11-08); which reader brings them back was not found. The constants
// keep the game's view. The copy is opened by the frustum record's margin, as
// it is read with the pose the render thread last drew; a reader that sizes
// or places things from it would see them a little smaller, and the opened
// copy has not been seen in game. The copy keeps the main view's shape, so a
// frustum record made from it later would be moved twice; none was traced.
using RenderViewFn = void(__stdcall*)(void*, float*, void*, std::uint32_t, std::uint32_t, void*, void*);
RenderViewFn g_renderView = nullptr;
std::atomic<bool> g_renderViewLogged{false};

void __stdcall RenderViewDetour(void* list, float* vp, void* camera, std::uint32_t arg4, std::uint32_t arg5, void* constants, void* arg7) {
    g_renderView(list, vp, camera, arg4, arg5, constants, arg7);
    float h[16];
    double a, b, sx = 0, sy = 0;
    if (!Published(h, a, b) || !frustum::IsMainView(vp, a, b, sx, sy)) return;
    float drawn[frustum::kMatrixFloats];
    if (!frustum::DrawnWidenedMatrix(vp, sx, sy, h, g_widenDeg, drawn)) return;
    std::memcpy(vp, drawn, sizeof drawn);
    if (!g_renderViewLogged.exchange(true))
        log::Line("cull: the render list's view-projection follows the drawn view after its constants (thread %lu), opened by %.1f degrees",
                  GetCurrentThreadId(), g_widenDeg);
}

}  // namespace

Found Find(const profile::Cull& cull, const std::vector<scan::Run>& runs) {
    Found found{};
    try {
        found.record = cull_recipes::FrustumRecordFunction(runs, cull.frustumJob);
    } catch (const std::runtime_error& e) {
        throw std::runtime_error("[cull] frustum_job, the function that hands a view's frustum to the job \"" + cull.frustumJob + "\": " +
                                 e.what());
    }
    try {
        found.view = cull_recipes::RenderViewFunction(runs, cull.renderView);
    } catch (const std::runtime_error& e) {
        throw std::runtime_error("[cull] render_view, the function that fills the render list's camera constants from the slot \"" +
                                 cull.renderView + "\": " + e.what());
    }
    return found;
}

void Install(const profile::Cull& cull, const Found& found) {
    g_widenDeg = cull.widenDeg;
    const std::uintptr_t record = found.record, view = found.view;
    const char* const recordName = "the frustum record function";
    const char* const viewName = "the render list's camera constants function";
    hooks::CreateHookOrThrow(record, reinterpret_cast<void*>(&Detour), &g_original, recordName);
    hooks::CreateHookOrThrow(view, reinterpret_cast<void*>(&RenderViewDetour), reinterpret_cast<void**>(&g_renderView), viewName);
    hooks::EnableHookOrThrow(record, recordName);
    hooks::EnableHookOrThrow(view, viewName);
    log::Line("cull: hooked the frustum record function at 0x%08X and the render list's camera constants function at 0x%08X: the main view "
              "is culled against the drawn view, its sides opened by %.1f degrees",
              static_cast<unsigned>(record), static_cast<unsigned>(view), g_widenDeg);
}

void Publish(bool on, const float h[16], double a, double b) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_on = on;
    if (!on) return;
    std::memcpy(g_h, h, sizeof g_h);
    g_a = a;
    g_b = b;
}

#ifdef UHT_DEV_INPUT
void SetEnabled(bool enabled) {
    if (g_enabled.exchange(enabled) != enabled)
        log::Line("cull: dev %s (%u records moved so far)", enabled ? "on" : "off: the game culls against its own view", g_moved.load());
}
#endif

}  // namespace uht::criterion::cull
