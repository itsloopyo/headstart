// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "eye_lens.h"
#include "eyes.h"
#include "game.h"
#include "red_frame.h"
#include "view_pose.h"

namespace uht::red::view {
namespace {

namespace log = cameraunlock::logging;

// The camera and what the builder fills, handed on untouched. From the build
// linked at 6B0DCF48 the publish recomputes the camera's pose before it calls
// the builder, so the pose goes on in a hook of the builder: a pose put on in a
// hook of the publish was overwritten.
using PublishFn = std::uintptr_t (*)(void* self, void* a, void* b, void* c);

PublishFn g_original = nullptr;
void (*g_place)(std::uint8_t* camera, const std::int32_t* fixed, const float* q) = nullptr;
std::atomic<std::uintptr_t> g_foliageReturn{0};
std::uintptr_t g_publishReturn = 0;
std::uint32_t g_poseOffset = 0, g_poseQuat = 0;
uht::view::PoseApplier* g_applier = nullptr;
uht::view::LeanQuery g_lean;

// The last frame's views, for the aim's checks on other threads: a seqlock, an
// odd count while a write is under way.
std::atomic<std::uint32_t> g_seq{0};
Last g_last{};
bool g_lastPosed = false;

std::atomic<std::uint32_t> g_calls{0}, g_placed{0}, g_posed{0}, g_faults{0};
std::uint64_t g_loggedAt = 0;
constexpr std::uint64_t kLogEveryMs = 60000;

bool ReadPose(const std::uint8_t* at, Pose& out) {
    __try {
        CU_SEH_MEMCPY(out.fixed, at, sizeof out.fixed);
        CU_SEH_MEMCPY(out.q, at + g_poseQuat, sizeof out.q);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

void WritePose(std::uint8_t* at, const Pose& p) {
    std::memcpy(at, p.fixed, sizeof p.fixed);
    std::memcpy(at + g_poseQuat, p.q, sizeof p.q);
}

void Store(const Pose& clean, const Pose* drawn) {
    std::uint32_t s = g_seq.load(std::memory_order_relaxed);
    g_seq.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    std::memcpy(g_last.clean, clean.q, sizeof g_last.clean);
    EyeMetres(clean, g_last.cleanEye);
    const Pose& d = drawn ? *drawn : clean;
    std::memcpy(g_last.drawn, d.q, sizeof g_last.drawn);
    EyeMetres(d, g_last.drawnEye);
    g_lastPosed = drawn != nullptr;
    g_seq.store(s + 2, std::memory_order_release);
}

std::string HeldBy() { return eyes::HeldBy(game::Held()); }
bool Aiming() { return game::Aiming(); }

void LogNow(void* self) {
    const std::uint64_t now = GetTickCount64();
    if (now - g_loggedAt < kLogEveryMs) return;
    g_loggedAt = now;
    log::Line("view: %u publishes, %u with the pose on, %u unreadable; the camera at %p, on %s",
              g_calls.load(), g_posed.load(), g_faults.load(), self, game::OnMainThread() ? "the main thread" : "another thread");
}

// The last publish's clean pose, for the next frame tick's Compute.
struct Published {
    bool have = false;
    void* self = nullptr;
    Pose clean{};
};
SRWLOCK g_publishedLock = SRWLOCK_INIT;
Published g_published;

// The view the frame tick computed, main thread only.
Last g_tickView{};
// The head of a player who stands inside the game in the next frame, for the publish.
SRWLOCK g_standingLock = SRWLOCK_INIT;
std::optional<eyes::Standing> g_standing;
bool g_tickPosed = false;

// When the frame tick last computed the pose (GetTickCount64). The tick runs
// only while the game is in its running state; a publish with no tick for this
// long draws no pose, so a pose is never left on while nothing computes it (the
// toggle, a lost tracker and the gates all act in the tick).
std::atomic<std::uint64_t> g_computedAt{0};
constexpr std::uint64_t kStaleMs = 1000;

std::uintptr_t Draw(void* self, void* a, void* b, void* c, std::uint8_t* at, const Pose& clean, const Pose& drawn) {
    WritePose(at, drawn);
    const std::uintptr_t r = g_original(self, a, b, c);
    // Put the clean pose back unless the builder replaced ours with its own.
    Pose now;
    if (ReadPose(at, now) && std::memcmp(&now, &drawn, sizeof now) == 0) WritePose(at, clean);
    return r;
}

bool Stale(std::uint64_t computedAt) { return computedAt && GetTickCount64() - computedAt > kStaleMs; }

// The pose the frame tick computed, the one the crosshair was placed for, on this clean view. Any thread.
std::optional<Posed> PosedFrom(const Pose& clean) {
    const std::uint64_t computedAt = g_computedAt.load(std::memory_order_relaxed);
    if (!computedAt || Stale(computedAt)) return std::nullopt;
    AcquireSRWLockShared(&g_standingLock);
    const std::optional<eyes::Standing> standing = g_standing;
    ReleaseSRWLockShared(&g_standingLock);
    if (standing) return Stood(clean, standing->lean, standing->turn, standing->slot);
    uht::pose::HeadPose applied;
    if (!g_applier->Last(applied)) return std::nullopt;
    return Tracked(clean, [](Vec3& location, Rot& rotation) { g_applier->ApplyLast(location, rotation); });
}

// The foliage's own look at what is in view, through a camera made for that alone.
void See(std::uint8_t* camera) {
    const std::optional<Posed> posed = FaceTheHead(camera, PosedFrom, g_place);
    if (!posed) return;
    if (posed->slot) eyes::See(camera, *posed->slot);
    static std::atomic<bool> said{false};
    if (!said.exchange(true, std::memory_order_relaxed)) log::Line("view: the game chose the plants in view from where the head faces");
}

std::uintptr_t Publish(void* self, void* a, void* b, void* c) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_foliageReturn.load(std::memory_order_acquire)) {
        const std::uintptr_t made = g_original(self, a, b, c);
        See(static_cast<std::uint8_t*>(a));
        return made;
    }
    // Other code calls the builder through the camera's vtable; only the
    // publish's own call is drawn from.
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g_publishReturn) return g_original(self, a, b, c);
    g_calls.fetch_add(1, std::memory_order_relaxed);
    auto* at = static_cast<std::uint8_t*>(self) + g_poseOffset;
    Pose clean;
    if (!ReadPose(at, clean) || !Unitish(clean.q)) {
        g_faults.fetch_add(1, std::memory_order_relaxed);
        return g_original(self, a, b, c);
    }
    LogNow(self);
    AcquireSRWLockExclusive(&g_publishedLock);
    g_published = {true, self, clean};
    ReleaseSRWLockExclusive(&g_publishedLock);
    g_placed.fetch_add(1, std::memory_order_relaxed);
    const bool stale = Stale(g_computedAt.load(std::memory_order_relaxed));
    static std::atomic<bool> wasStale{false};
    if (wasStale.exchange(stale, std::memory_order_relaxed) != stale) {
        if (stale) log::Line("view: no frame tick for %llu ms, so the camera is drawn without the pose until one comes", kStaleMs);
        else log::Line("view: the frame tick is back, and the pose with it");
    }
    const std::optional<Posed> posed = PosedFrom(clean);
    Store(clean, posed ? &posed->pose : nullptr);
    if (!posed) return g_original(self, a, b, c);
    if (posed->slot) eyes::Placed(posed->pose.fixed, posed->pose.q, *posed->slot);
    else g_posed.fetch_add(1, std::memory_order_relaxed);
    return Draw(self, a, b, c, at, clean, posed->pose);
}

}  // namespace

void Install(std::uintptr_t base, const discover::Found& found, uht::view::PoseApplier& applier,
             const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g_applier = &applier;
    g_poseOffset = found.poseOffset;
    g_publishReturn = base + found.publishReturn;
    g_poseQuat = found.poseQuat;
    g_lean = lean;
    applier.SetZoomCompensation(profile.zoom.enabled);
    applier.SetHorizonLean(profile.position.horizon);
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* target = reinterpret_cast<void*>(base + found.publishParams);
    cameraunlock::hooks::CreateHookOrThrow(target, &Publish, &g_original, "the camera publish's params builder");
    cameraunlock::hooks::EnableHookOrThrow(target, "the camera publish's params builder");
    log::Line("view: the camera publish's params builder is hooked; the camera's pose is at +0x%X", g_poseOffset);
}

void InstallFoliage(std::uintptr_t base, const stereo_sites::Foliage& foliage) {
    g_place = reinterpret_cast<decltype(g_place)>(base + foliage.place);
    g_foliageReturn.store(base + foliage.told, std::memory_order_release);
}

Snapshot LastView(Last& out) {
    for (int tries = 0; tries < 4; ++tries) {
        const std::uint32_t s = g_seq.load(std::memory_order_acquire);
        if (s & 1u) continue;
        Last copy = g_last;
        const bool posed = g_lastPosed;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_seq.load(std::memory_order_relaxed) != s) continue;
        out = copy;
        return posed ? Snapshot::Posed : Snapshot::Clean;
    }
    return Snapshot::Busy;
}

void Tick() {
    AcquireSRWLockShared(&g_publishedLock);
    const Published p = g_published;
    ReleaseSRWLockShared(&g_publishedLock);
    if (!p.have) return;
    double m[3];
    EyeMetres(p.clean, m);
    Vec3 location = frame::FromRed(m);
    Rot rotation = frame::RotFromRed(p.clean.q);
    static Placing placing;
    const bool placed = placing.Goes(g_placed.load(std::memory_order_relaxed));
    std::optional<eyes::Standing> standing = eyes::Stand(location, rotation, placed && game::Held().empty(), *g_applier, g_lean);
    AcquireSRWLockExclusive(&g_standingLock);
    g_standing = standing;
    ReleaseSRWLockExclusive(&g_standingLock);
    if (standing) {
        g_computedAt.store(GetTickCount64(), std::memory_order_relaxed);
        g_tickPosed = true;
        std::memcpy(g_tickView.clean, p.clean.q, sizeof g_tickView.clean);
        std::memcpy(g_tickView.cleanEye, m, sizeof m);
        frame::QuatToRed(standing->turn, g_tickView.drawn);
        frame::ToRed({location.x + standing->lean.X, location.y + standing->lean.Y, location.z + standing->lean.Z}, g_tickView.drawnEye);
        return;
    }
    g_applier->Compute(reinterpret_cast<std::uintptr_t>(p.self), location, rotation, game::Fov(), HeldBy, g_lean, Aiming);
    g_computedAt.store(GetTickCount64(), std::memory_order_relaxed);
    uht::pose::HeadPose applied;
    g_tickPosed = g_applier->Last(applied);
    std::memcpy(g_tickView.clean, p.clean.q, sizeof g_tickView.clean);
    std::memcpy(g_tickView.cleanEye, m, sizeof m);
    if (g_tickPosed) {
        frame::RotToRed(rotation, g_tickView.drawn);
        frame::ToRed(location, g_tickView.drawnEye);
    } else {
        std::memcpy(g_tickView.drawn, p.clean.q, sizeof g_tickView.drawn);
        std::memcpy(g_tickView.drawnEye, m, sizeof m);
    }
}

Snapshot TickView(Last& out) {
    out = g_tickView;
    return g_tickPosed ? Snapshot::Posed : Snapshot::Clean;
}

}  // namespace uht::red::view
