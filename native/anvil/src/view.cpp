// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "anvil_math.h"
#include "cull_guard.h"
#include "game.h"
#include "lean.h"
#include "pose_applier.h"

namespace uht::anvil::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hw = ::cameraunlock::hooks::hw_breakpoint;

// The camera's virtual function the publish calls on its copies. What it returns, if anything, is passed on.
using FxFn = std::uintptr_t(__fastcall*)(void* camera, float* position, float* rotation, float* fov);

// How many slots of a camera's vtable are copied. The game's classes carry no record of how long a vtable is; the
// longest camera vtable has to fit, and the copy has to stay inside the image.
constexpr std::uint32_t kCopiedSlots = 256;
// How many camera classes can be taken: one copy of a vtable for each.
constexpr int kTables = 8;
// More cameras than a manager holds; a count past it is not a live array.
constexpr std::uint32_t kMaxCameras = 256;
constexpr DWORD kLookEveryMs = 50;
// The debug register the frustum builder's breakpoint takes.
constexpr int kFrustumSlot = 0;
// How many changes of the published camera are logged.
constexpr int kCameraChangesLogged = 16;
// How many vtable pointers that were refused are remembered, so each is logged once.
constexpr int kRefusedKept = 16;

struct Table {
    // The game's vtable, the copy cameras are pointed at, and the game's own function in the slot.
    std::uintptr_t original = 0;
    std::uintptr_t* copy = nullptr;
    FxFn fx = nullptr;
};

struct Drawn {
    View clean, drawn;
};

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    bool leanOn = false;
    lean::Context leanContext;

    // Written by the thread that looks for cameras; an entry is whole before any camera points at its copy.
    Table tables[kTables];
    std::atomic<int> tableCount{0};
    std::uintptr_t refused[kRefusedKept] = {};
    int refusedCount = 0;

    // Whether a publish is posing: the applier is used by one thread at a time.
    std::atomic<bool> busy{false};
    std::atomic<bool> dead{false};
    bool loggedFirst = false;
    std::string lastSaid;
    std::uintptr_t lastCamera = 0;
    int cameraChanges = 0;

    // The clean view and the drawn one of the last frame a pose went on, for the frustum builder's breakpoint, which
    // may be reached on another thread. `posed` is false while the view is drawn as the game made it.
    SRWLOCK drawnLock = SRWLOCK_INIT;
    Drawn last;
    std::atomic<bool> posed{false};
    std::atomic<bool> saidMoved{false}, saidDrawn{false};
};

State* g = nullptr;

// Stops posing for good: nothing may unwind through the game's frames.
void Die(const char* what) {
    g->dead.store(true);
    g->posed.store(false);
    log::Line("FATAL: view: %s; the view is drawn as the game makes it from here on", what);
}

void Say(const std::string& why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", why.c_str());
}

// Why the game's test of its menu manager (found::Menu) holds the pose, or "" while it passes.
std::string MenuUp() {
    const found::Menu& m = g->setup.found.menu;
    const std::optional<std::uintptr_t> manager = game::Read<std::uintptr_t>(game::At(m.manager));
    if (!manager) return "the game has no menu manager yet";
    const std::optional<std::uintptr_t> stack = game::Read<std::uintptr_t>(*manager + m.stack);
    if (!stack) return "the game's menu manager has no menu stack";
    for (const std::uint32_t at : m.counts) {
        const std::optional<std::uint16_t> count = game::Read<std::uint16_t>(*stack + at);
        if (!count) return "the game's menu stack does not read";
        if (*count) {
            char why[96];
            std::snprintf(why, sizeof why, "a menu is up (the menu stack's count at +0x%X is %u)", at, *count);
            return why;
        }
    }
    const std::optional<std::uint8_t> flag = game::Read<std::uint8_t>(*stack + m.flag);
    if (!flag) return "the game's menu stack does not read";
    if (*flag) {
        char why[96];
        std::snprintf(why, sizeof why, "a menu is up (the menu stack's byte at +0x%X is %u)", m.flag, *flag);
        return why;
    }
    return "";
}

void NoteCamera(std::uintptr_t camera) {
    if (camera == g->lastCamera) return;
    g->lastCamera = camera;
    if (g->cameraChanges >= kCameraChangesLogged) return;
    ++g->cameraChanges;
    std::uintptr_t original = 0;
    const std::uintptr_t copy = *reinterpret_cast<const std::uintptr_t*>(camera);
    for (int i = 0; i < g->tableCount.load(); ++i)
        if (reinterpret_cast<std::uintptr_t>(g->tables[i].copy) == copy) original = g->tables[i].original;
    log::Line("view: the camera published is %p, of the class whose vtable is at +0x%llX%s", reinterpret_cast<void*>(camera),
              static_cast<unsigned long long>(original ? original - game::At(0) : 0),
              g->cameraChanges == kCameraChangesLogged ? " (later changes are not logged)" : "");
}

void NotPosed() {
    g->applier->NoPose();
    g->posed.store(false);
}

void Pose(std::uintptr_t camera, float* position, float* rotation, const float* fov) {
    NoteCamera(camera);
    const std::optional<View> clean = ReadView(position, rotation);
    // The field of view is an angle in radians; which way across the picture it is measured does not matter here,
    // zoom compensation takes only its ratio to the widest the game has drawn at.
    const double fovDeg = *fov / kDeg;
    if (!clean || !std::isfinite(fovDeg) || fovDeg < 1 || fovDeg > 170) {
        Say("the camera published does not read as a camera (its position, rotation or field of view out of range); the pose is held off");
        NotPosed();
        return;
    }
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m looking (%.3f %.3f %.3f), field of view %.1f, on thread %lu", clean->eye.x, clean->eye.y,
                  clean->eye.z, clean->forward.x, clean->forward.y, clean->forward.z, fovDeg, GetCurrentThreadId());
    }
    uht::view::LeanQuery query;
    if (g->leanOn) {
        // The world a lean is cast in is the one the camera's entity is in. One that does not read as an object of the
        // game's is not handed to the game's cast: the lean then goes unclamped, as a query that could not run.
        const found::Found& f = g->setup.found;
        const std::uintptr_t entity = game::Read<std::uintptr_t>(camera + f.camera.entity).value_or(0);
        const std::uintptr_t world = entity ? game::Read<std::uintptr_t>(entity + f.ray.value->world).value_or(0) : 0;
        const std::uintptr_t vtable = world ? game::Read<std::uintptr_t>(world).value_or(0) : 0;
        const std::uintptr_t base = game::At(0);
        g->leanContext.world = vtable > base && vtable - base < g->setup.image->SizeOfImage() ? world : 0;
        query = {&lean::Query, &g->leanContext};
    }
    Vec3 location;
    Rot turned;
    ToShared(*clean, location, turned);
    g->applier->Compute(1, location, turned, uht::view::DrawnFov(fovDeg), [] { return MenuUp(); }, query);
    pose::HeadPose head;
    if (!g->applier->Last(head)) {
        g->posed.store(false);
        return;
    }
    View drawn = FromShared(location, turned);
    AcquireSRWLockExclusive(&g->drawnLock);
    g->last = {*clean, drawn};
    ReleaseSRWLockExclusive(&g->drawnLock);
    g->posed.store(true);
    const float games[4] = {rotation[0], rotation[1], rotation[2], rotation[3]};
    WriteView(drawn, games, position, rotation);
}

// The publish's call, with the game's own function already run on the copies.
void Published(void* camera, float* position, float* rotation, float* fov) {
    if (g->dead.load()) return;
    // A second publish at the same moment is drawn as the game made it.
    bool idle = false;
    if (!g->busy.compare_exchange_strong(idle, true)) return;
    try {
        Pose(reinterpret_cast<std::uintptr_t>(camera), position, rotation, fov);
    } catch (const std::exception& e) {
        Die(e.what());
    } catch (...) {
        Die("a C++ exception that is not a std::exception");
    }
    g->busy.store(false);
}

template <int N>
std::uintptr_t __fastcall Fx(void* camera, float* position, float* rotation, float* fov) {
    const std::uintptr_t result = g->tables[N].fx(camera, position, rotation, fov);
    Published(camera, position, rotation, fov);
    return result;
}

constexpr FxFn kFx[kTables] = {&Fx<0>, &Fx<1>, &Fx<2>, &Fx<3>, &Fx<4>, &Fx<5>, &Fx<6>, &Fx<7>};

// The copy of `vtable` cameras are pointed at, made the first time a camera of that class is seen; null for something
// that is not a vtable of the game's with a function in the slot, and once every table is taken.
std::uintptr_t* CopyOf(std::uintptr_t vtable) {
    const int count = g->tableCount.load();
    for (int i = 0; i < count; ++i) {
        if (g->tables[i].original == vtable) return g->tables[i].copy;
        // A camera already taken.
        if (reinterpret_cast<std::uintptr_t>(g->tables[i].copy) == vtable) return nullptr;
    }
    const cameraunlock::memory::pe::Image& image = *g->setup.image;
    const std::uintptr_t base = game::At(0);
    const std::uint32_t slot = g->setup.found.camera.fx / 8;
    const auto refuse = [&](const char* why) -> std::uintptr_t* {
        for (int i = 0; i < g->refusedCount; ++i)
            if (g->refused[i] == vtable) return nullptr;
        if (g->refusedCount < kRefusedKept) {
            g->refused[g->refusedCount++] = vtable;
            log::Line("view: a camera the manager holds is not taken, so it is drawn without the head pose: %s (its vtable pointer is %p)", why,
                      reinterpret_cast<void*>(vtable));
        }
        return nullptr;
    };
    if (vtable < base || vtable - base + std::uint64_t{kCopiedSlots} * 8 > image.SizeOfImage()) return refuse("its vtable is not in the game's image");
    const std::uint32_t rva = static_cast<std::uint32_t>(vtable - base);
    bool constant = false;
    for (const cameraunlock::memory::pe::Section& s : image.Sections())
        if (s.Contains(rva, 8)) constant = !s.Writable() && !s.Executable();
    if (!constant) return refuse("its vtable is not in the game's constants");
    const std::uintptr_t fx = *reinterpret_cast<const std::uintptr_t*>(vtable + std::uintptr_t{slot} * 8);
    if (fx < base || !image.Text().Contains(fx - base)) return refuse("its vtable holds no function of the game's in the slot the publish calls");
    if (count == kTables) return refuse("more camera classes than the backend takes");

    Table& t = g->tables[count];
    t.original = vtable;
    t.fx = reinterpret_cast<FxFn>(fx);
    t.copy = new std::uintptr_t[kCopiedSlots];
    std::memcpy(t.copy, reinterpret_cast<const void*>(vtable), kCopiedSlots * sizeof(std::uintptr_t));
    t.copy[slot] = reinterpret_cast<std::uintptr_t>(kFx[count]);
    g->tableCount.store(count + 1);
    log::Line("view: cameras of the class whose vtable is at +0x%X are taken (the function the publish calls on them is at +0x%llX)", rva,
              static_cast<unsigned long long>(fx - base));
    return t.copy;
}

// Swaps a camera's vtable pointer for the copy's if it still is `vtable`. The camera may be freed memory by now, so a
// fault in the write is taken here and the camera left.
void Repoint(std::uintptr_t camera, std::uintptr_t vtable, std::uintptr_t* copy) {
    __try {
        InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(camera), copy, reinterpret_cast<void*>(vtable));
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
    }
}

// Points every camera the manager holds at the copy of its vtable. A camera is written only while its vtable pointer
// still is the one read, so memory that has stopped being a camera in between is left alone.
void TakeCameras() {
    const found::Camera& c = g->setup.found.camera;
    const std::uintptr_t manager = game::Read<std::uintptr_t>(game::At(c.manager)).value_or(0);
    if (!manager) return;
    const std::uintptr_t cameras = game::Read<std::uintptr_t>(manager + c.cameras).value_or(0);
    const std::uint32_t count = game::Read<std::uint16_t>(manager + c.count).value_or(0);
    if (!cameras || count > kMaxCameras) return;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uintptr_t camera = game::Read<std::uintptr_t>(cameras + std::uintptr_t{i} * 8).value_or(0);
        const std::uintptr_t vtable = camera ? game::Read<std::uintptr_t>(camera).value_or(0) : 0;
        if (!vtable) continue;
        std::uintptr_t* copy = CopyOf(vtable);
        if (!copy) continue;
        Repoint(camera, vtable, copy);
    }
}

void LookForCameras() {
    while (!g->dead.load()) {
        try {
            TakeCameras();
        } catch (const std::exception& e) {
            Die(e.what());
        }
        Sleep(kLookEveryMs);
    }
}

// The frustum builder, between its sixth plane and what it derives from the planes. Runs on whichever thread builds
// a frustum, before the instruction; nothing is let out of it.
void FrustumBuilt(CONTEXT& context) {
    if (!g->posed.load()) return;
    auto* planes = reinterpret_cast<float*>(context.Rcx - g->setup.found.frustum.value->planesBelowRcx);
    AcquireSRWLockShared(&g->drawnLock);
    const Drawn last = g->last;
    ReleaseSRWLockShared(&g->drawnLock);
    const std::optional<cull::Frustum> f = cull::AtEye(planes, last.clean.eye);
    if (!f) return;
    if (!cull::BuiltFromClean(planes, *f, last.clean, last.drawn)) {
        if (!g->saidDrawn.exchange(true)) log::Line("cull: a frustum at the eye is already the drawn view's and is left as the game built it");
        return;
    }
    cull::Move(planes, last.clean, last.drawn);
    if (!g->saidMoved.exchange(true))
        log::Line("cull: the game builds its frustum at the eye from the clean view; it is moved to the drawn view (near plane %.3f m from the eye, "
                  "half-angle tangents %.4f and %.4f)", f->nearClip, f->tanWide, f->tanNarrow);
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    if (setup.found.camera.fx / 8 >= kCopiedSlots) throw std::runtime_error("the camera's virtual function is past the part of a vtable the backend copies");
    g = new State();
    g->setup = setup;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    if (profile.collision.enabled && setup.found.ray.value) {
        lean::Install(*setup.found.ray.value, profile.collision.radiusCm);
        g->leanOn = true;
    }
    if (setup.found.frustum.value) {
        hw::Set(kFrustumSlot, game::At(setup.found.frustum.value->afterPlanes), &FrustumBuilt);
        log::Line("cull: a breakpoint is on the frustum builder (+0x%X); no code is written", setup.found.frustum.value->afterPlanes);
    }
    std::thread(LookForCameras).detach();
    log::Line("view: looking for the camera manager's cameras every %lu ms", kLookEveryMs);
}

}  // namespace uht::anvil::view
