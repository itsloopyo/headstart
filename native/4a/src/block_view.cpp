// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Metro Exodus's camera path (view_shared.h): the view builder, the carried
// light's rows and the player's first-person items.

#include <Windows.h>

#include <atomic>
#include <cstring>
#include <optional>
#include <stdexcept>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_marker_overlay.h"
#include "keep_registers.h"
#include "live_light.h"
#include "view_shared.h"
#ifdef UHT_DEV_INPUT
#include "write_watch.h"
#endif

namespace uht::four_a::view {
namespace {

namespace log = ::cameraunlock::logging;

// The builder takes the block and the three rows it builds the view from: the
// position, forward and up, which every caller points into the block itself
// (metro-exodus-enhanced-edition-headtracking src/camera_hook.cpp, ViewBuilderFn).
// It reads nothing else of the camera's basis (both Steam builds' builders).
using BuilderFn = void(__fastcall*)(void* block, float* position, float* forward, float* up);
using NarrowFn = void*(__fastcall*)(void* dst, const void* src);
using RowWriterFn = void(__fastcall*)(void* entity, void* handle, float* rows);
// place(component, matrix, arg): the attached item's world matrix as doubles into `matrix` (FindHudSync).
// `arg` goes on to a virtual call unread, so all of r8 is handed through.
using HudItemFn = std::uintptr_t(__fastcall*)(void* component, double* matrix, std::uintptr_t arg);

BuilderFn g_originalBuilder = nullptr;
NarrowFn g_originalNarrow = nullptr;
RowWriterFn g_originalRowWriter = nullptr;
HudItemFn g_originalHudItem = nullptr;

// Fixed once InstallBlock returns; the hooks only read them.
bool g_haveFollow = false;
values::Chain g_follow;
double g_followMultiplier = 0;
HudSync g_hudSync;

// The turn the narrowing or the row writer applies to the followed object's
// rows, published by the builder. The object is read alone first: both run for
// every transform in the frame, and nearly all of them are not the torch.
std::atomic<std::uintptr_t> g_turnObject{0};
SRWLOCK g_turnLock = SRWLOCK_INIT;
float g_turnClean[3][4], g_turnDrawn[3][4];
std::atomic<bool> g_rowsWritten{false};

// The row writer starts from the rows it is handed (it adds to their position),
// so the turn it left there last time is taken back before it runs again. It
// runs for every transform, so the rows are matched before the lock is taken.
SRWLOCK g_writtenLock = SRWLOCK_INIT;
std::atomic<float*> g_writtenRows{nullptr};
float g_writtenClean[16], g_writtenTurned[16];

// Only the thread that builds the view touches these.
std::uintptr_t g_loggedFollow = 1;
int g_framesUnwritten = 0;

// How many frames the carried object's rows may go unwritten before the log
// says so (and a dev build arms its write watch), and when the watch reports.
constexpr int kUnwrittenFrames = 300;
#ifdef UHT_DEV_INPUT
constexpr int kWatchReportFrames = 900;
// The four bytes of the carried object the watch is put on.
constexpr std::uintptr_t kWatchedField = 0x40;
#endif

// The followed object, or 0 while it does not read (no torch, a menu, a load).
void PublishFollow(const Camera& clean, const Camera& drawn, bool moved) {
    if (!g_haveFollow) return;
    const std::optional<std::uint64_t> object = values::Read(g_follow, g_context.base);
    const std::uintptr_t at = object ? static_cast<std::uintptr_t>(*object) : 0;
    if (at != g_loggedFollow) {
        g_loggedFollow = at;
        g_framesUnwritten = 0;
        if (at) log::Line("follow: the carried object is at %p; its rows turn by %.2f of the head", reinterpret_cast<void*>(at), g_followMultiplier);
        else log::Line("follow: the carried object does not read; nothing turns with the head");
    }
    if (!at || !moved) {
        g_turnObject.store(0, std::memory_order_release);
        return;
    }
    if (g_rowsWritten.exchange(false, std::memory_order_acq_rel)) g_framesUnwritten = 0;
    else if (++g_framesUnwritten == kUnwrittenFrames) {
        log::Line("follow: neither the matrix narrowing (+0x%zX) nor the row writer (+0x%zX) has written the carried object's rows in %d frames; it does not turn",
                  kEntityTransform, kWrittenTransform, kUnwrittenFrames);
#ifdef UHT_DEV_INPUT
        write_watch::ArmFromOwnThread(at + kWatchedField);
#endif
    }
#ifdef UHT_DEV_INPUT
    else if (g_framesUnwritten == kWatchReportFrames) {
        write_watch::LogHits(g_context.base, at);
    }
#endif
    AcquireSRWLockExclusive(&g_turnLock);
    Rows(clean, g_turnClean);
    Rows(drawn, g_turnDrawn);
    ReleaseSRWLockExclusive(&g_turnLock);
    g_turnObject.store(at, std::memory_order_release);
}

// The lean the player's first-person items take this frame, and the player's
// reference their parent field must hold; 0 while the head is not posed. The
// placement runs for every attached item, so it reads the player before the lock.
SRWLOCK g_leanLock = SRWLOCK_INIT;
std::atomic<std::uintptr_t> g_leanPlayer{0};
double g_lean[3] = {};
std::atomic<bool> g_loggedLean{false};

void PublishLean(const Camera& clean, const Camera& drawn, bool moved) {
    if (!g_hudSync.place) return;
    const std::optional<std::uint64_t> player = moved ? values::Read(g_hudSync.player, g_context.base) : std::nullopt;
    AcquireSRWLockExclusive(&g_leanLock);
    g_leanPlayer.store(player ? static_cast<std::uintptr_t>(*player) : 0, std::memory_order_release);
    for (int k = 0; k < 3; ++k) g_lean[k] = static_cast<double>(drawn.position[k]) - clean.position[k];
    ReleaseSRWLockExclusive(&g_leanLock);
}

// The player's hands, weapon and lighter are placed off the clean camera, so
// the posed eye would see round them. Moved by the eye's offset they keep the
// place on the drawn view they have unposed, and keep the game's aim. Unlike
// the narrowing this needs no register-keeping stub: place makes virtual
// calls, so no caller can count on a volatile register surviving it.
std::uintptr_t __fastcall HudItemDetour(void* component, double* matrix, std::uintptr_t arg) {
    const std::uintptr_t result = g_originalHudItem(component, matrix, arg);
    if (!g_leanPlayer.load(std::memory_order_acquire)) return result;
    AcquireSRWLockShared(&g_leanLock);
    const std::uintptr_t player = g_leanPlayer.load(std::memory_order_relaxed);
    const double lean[3] = {g_lean[0], g_lean[1], g_lean[2]};
    ReleaseSRWLockShared(&g_leanLock);
    if (!player) return result;
    using cameraunlock::memory::SafeRead;
    std::uintptr_t slot = 0, ref = 0, parentSlot = 0, parent = 0;
    if (!SafeRead(reinterpret_cast<std::uintptr_t>(component) + g_hudSync.owner, slot) || !slot || !SafeRead(slot, ref) || !ref)
        return result;
    if (!SafeRead(ref - g_hudSync.adjust + g_hudSync.parent, parentSlot) || !parentSlot || !SafeRead(parentSlot, parent) || parent != player)
        return result;
    // The matrix's fourth row of doubles is the item's position.
    for (int k = 0; k < 3; ++k) matrix[12 + k] += lean[k];
    if (!g_loggedLean.load(std::memory_order_relaxed) && !g_loggedLean.exchange(true)) log::Line("view: the player's first-person items are moved with the eye");
    return result;
}

void __fastcall BuilderDetour(void* block, float* position, float* forward, float* up) {
    if (reinterpret_cast<std::uintptr_t>(block) != g_context.block) {
        g_originalBuilder(block, position, forward, up);
        return;
    }
    const Camera clean = Handed(position, forward, up);
    if (!BasisHolds(clean)) {
        g_turnObject.store(0, std::memory_order_release);
        PublishLean(clean, clean, false);
        g_originalBuilder(block, position, forward, up);
        return;
    }
    float* const m00At =
        g_context.projectionM11 ? reinterpret_cast<float*>(static_cast<std::uint8_t*>(block) + g_context.projectionM11 - kM11FromM00) : nullptr;
    float m00 = 0, m11 = 0;
    if (m00At) {
        m00 = m00At[0];
        m11 = m00At[kM11Index];
        g_projection.GameOwn(m00, m11);
    }
    Held held;
    SharedView v;
    const SharedView start = ToShared(clean);
    const double gameFov = VerticalFovDeg(m11);
    const bool moved = PoseView(start, gameFov, v, held);
    const float scale = FovScale(gameFov, held);
    const float drawnM11 = m11 * scale;
    uht::view::PublishAimMarker(g_context.applier->MarkerOpacity(), start.rotation, v.rotation, {gameFov > 0 ? 1.0 / drawnM11 : 0, true});
    if (m00At) {
        m00At[0] = m00 * scale;
        m00At[kM11Index] = drawnM11;
        g_projection = {m00, m11, m00At[0], m00At[kM11Index]};
    }
    const Camera drawn = ToEngine(v, clean);
    PublishFollow(clean, drawn, moved);
    PublishLean(clean, drawn, moved);
    if (!moved) {
        g_originalBuilder(block, position, forward, up);
        return;
    }
    LogReaching();
    // The engine derives its view, view-projection and frustum from these, so
    // culling follows the head; everything that reads the block afterwards
    // (the aim, the shot, the AI) gets the game's own camera back.
    Copy3(position, drawn.position);
    Copy3(forward, drawn.forward);
    Copy3(up, drawn.up);
    g_originalBuilder(block, position, forward, up);
    Copy3(position, clean.position);
    Copy3(forward, clean.forward);
    Copy3(up, clean.up);
}

// The narrowing writes the object's float rows from its double transform last
// in the frame, so the rows are turned after it, where nothing writes them again
// (metro-exodus-enhanced-edition-headtracking's notes, "The float basis is a COPY").
void* __fastcall NarrowDetour(void* dst, const void* src) {
    void* result = g_originalNarrow(dst, src);
    const std::uintptr_t object = g_turnObject.load(std::memory_order_acquire);
    if (!object || reinterpret_cast<std::uintptr_t>(dst) != object + kEntityTransform) return result;
    g_rowsWritten.store(true, std::memory_order_release);
    float(*rows)[4] = static_cast<float(*)[4]>(dst);
    AcquireSRWLockShared(&g_turnLock);
    ::cameraunlock::effects::CarryTurn(rows, g_turnClean, g_turnDrawn, uht::view::LightMultiplier());
    ReleaseSRWLockShared(&g_turnLock);
    return result;
}

void __fastcall RowWriterDetour(void* entity, void* handle, float* rows) {
    if (rows == g_writtenRows.load(std::memory_order_acquire)) {
        AcquireSRWLockExclusive(&g_writtenLock);
        if (rows == g_writtenRows.load(std::memory_order_relaxed)) {
            if (std::memcmp(rows, g_writtenTurned, sizeof(g_writtenTurned)) == 0) std::memcpy(rows, g_writtenClean, sizeof(g_writtenClean));
            g_writtenRows.store(nullptr, std::memory_order_relaxed);
        }
        ReleaseSRWLockExclusive(&g_writtenLock);
    }
    g_originalRowWriter(entity, handle, rows);
    const std::uintptr_t object = g_turnObject.load(std::memory_order_acquire);
    if (!object || reinterpret_cast<std::uintptr_t>(rows) != object + kWrittenTransform) return;
    g_rowsWritten.store(true, std::memory_order_release);
    AcquireSRWLockExclusive(&g_writtenLock);
    std::memcpy(g_writtenClean, rows, sizeof(g_writtenClean));
    AcquireSRWLockShared(&g_turnLock);
    ::cameraunlock::effects::CarryTurn(reinterpret_cast<float(*)[4]>(rows), g_turnClean, g_turnDrawn, uht::view::LightMultiplier());
    ReleaseSRWLockShared(&g_turnLock);
    std::memcpy(g_writtenTurned, rows, sizeof(g_writtenTurned));
    g_writtenRows.store(rows, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_writtenLock);
}

}  // namespace

bool InstallBlock(const Resolved& resolved, std::uintptr_t moduleBase, const profile::Profile& prof, double lightMultiplier) {
    if (!prof.follows.empty() && resolved.pipeline.narrow != 0)
        if (const auto v = resolved.values.find(prof.follows[0].component); v != resolved.values.end()) {
            g_haveFollow = true;
            g_follow = v->second;
            g_followMultiplier = lightMultiplier;
        }
    // Set before the builder is hooked: its detour publishes the lean from it.
    g_hudSync = resolved.hudSync;

    Hook(moduleBase + resolved.pipeline.viewBuilder, reinterpret_cast<void*>(&BuilderDetour), reinterpret_cast<void**>(&g_originalBuilder),
         "the view builder");
    log::Line("view: made the hook on the view builder at RVA 0x%X for the camera block at RVA 0x%X", resolved.pipeline.viewBuilder,
              resolved.pipeline.cameraBlock);
    if (g_haveFollow) {
        Hook(moduleBase + resolved.pipeline.narrow, keep::Stub(reinterpret_cast<void*>(&NarrowDetour)),
             reinterpret_cast<void**>(&g_originalNarrow), "the matrix narrowing");
        log::Line("view: made the hook on the matrix narrowing at RVA 0x%X for %s, led by %.2f", resolved.pipeline.narrow,
                  prof.follows[0].component.c_str(), g_followMultiplier);
        if (resolved.rowWriter) {
            Hook(moduleBase + resolved.rowWriter, reinterpret_cast<void*>(&RowWriterDetour), reinterpret_cast<void**>(&g_originalRowWriter),
                 "the transform row writer");
            log::Line("view: made the hook on the transform row writer at RVA 0x%X for %s", resolved.rowWriter, prof.follows[0].component.c_str());
        }
    }
    if (g_hudSync.place) {
        Hook(moduleBase + g_hudSync.place, reinterpret_cast<void*>(&HudItemDetour), reinterpret_cast<void**>(&g_originalHudItem),
             "the attached items' placement");
        log::Line("view: made the hook on the attached items' placement at RVA 0x%X; the player's first-person items ride the lean", g_hudSync.place);
    }
    return g_haveFollow;
}

}  // namespace uht::four_a::view
