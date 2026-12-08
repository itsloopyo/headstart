// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_view.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "camera_matrix.h"
#include "profile_shared.h"

namespace uht::rage::iv::view {
namespace {

namespace log = cameraunlock::logging;

// __thiscall(render viewport*, const Matrix34*), reached as __fastcall with edx unused.
using SetCamera = void(__fastcall*)(void* viewport, void* edx, const float* camera);
// __thiscall(render viewport*, vertical FOV, aspect, near, far).
using Perspective = void(__fastcall*)(void* viewport, void* edx, float fov, float aspect, float nearZ, float farZ);

struct State {
    Layout layout;
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::function<std::string()> heldBy;
    std::function<std::string()> online;
    std::atomic<bool> onlineLogged{false};
    SetCamera original = nullptr;
    Extras extras;
    Perspective perspective = nullptr;
    std::atomic<bool> nearLogged{false};
    std::atomic<void*> logged{nullptr};
    SRWLOCK frameLock = SRWLOCK_INIT;
    std::optional<Frame> frame;
};
State* g = nullptr;

bool IsGameViewport(const std::uint8_t* viewport) {
    std::uintptr_t vtable;
    std::memcpy(&vtable, viewport - g->layout.renderViewport, sizeof(vtable));
    return vtable == g->layout.viewportVtable;
}

void __fastcall Detour(void* viewport, void* edx, const float* camera) {
    const auto* vp = static_cast<const std::uint8_t*>(viewport);
    if (!IsGameViewport(vp)) return g->original(viewport, edx, camera);
    if (const std::string why = g->online(); !why.empty()) {
        if (!g->onlineLogged.exchange(true)) log::Line("view: %s; the game's own view, untouched", why.c_str());
        AcquireSRWLockExclusive(&g->frameLock);
        g->frame.reset();
        ReleaseSRWLockExclusive(&g->frameLock);
        if (g->extras.firstPerson) g->extras.firstPerson->Reset();
        if (g->extras.frame) g->extras.frame();
        return g->original(viewport, edx, camera);
    }
    if (g->extras.frame) g->extras.frame();
    const float xScale = ProjectionScale(vp, g->layout.projection, 0);
    const float yScale = ProjectionScale(vp, g->layout.projection, kProjectionScaleUp);
    // No projection yet (the viewport's first frames): no FOV to compensate with.
    if (!(xScale > 0.0f && yScale > 0.0f)) return g->original(viewport, edx, camera);
    if (g->logged.exchange(viewport) != viewport) {
        log::Line("view: the game viewport's render viewport at 0x%x takes the head pose (thread %lu)",
                  static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(viewport)), GetCurrentThreadId());
    }
    alignas(16) float drawn[kMatrixFloats];
    std::memcpy(drawn, camera, sizeof(drawn));
    const double fov = VerticalFovDeg(yScale);
    // First person and the pose take the cutscene gates differently (CutsceneLifted); the
    // pose asks again when first person reached one.
    const ::uht::profile::FirstPersonAnswer firstPersonHeld =
        g->extras.firstPerson ? ::uht::profile::AskForFirstPerson(g->heldBy) : ::uht::profile::FirstPersonAnswer{"", false};
    const std::string held = firstPersonHeld.standsForPose ? firstPersonHeld.held : g->heldBy();
    SharedView v = FromMatrix(drawn);
    const bool moved = g->extras.firstPerson && g->extras.firstPerson->Frame(camera, firstPersonHeld.held, fov, v);
    const SharedView before = v;
    // First person keeps the game camera's FOV, so its view counts as the game camera's for zoom.
    g->applier->Compute(reinterpret_cast<std::uintptr_t>(viewport), v.location, v.rotation, fov,
                        [&held] { return held; }, g->extras.lean, g->extras.aiming);
    // An unposed view is handed on exactly as the game made it, so a frame's
    // clean and drawn cameras are the same bytes whenever no pose is on it and
    // the view is not in first person.
    if (moved || std::memcmp(&before, &v, sizeof(v)) != 0) ToMatrix(v, drawn);
    Frame f;
    std::memcpy(f.clean, camera, sizeof(f.clean));
    std::memcpy(f.drawn, drawn, sizeof(f.drawn));
    f.tanX = 1.0 / xScale;
    f.tanY = 1.0 / yScale;
    f.tick = GetTickCount64();
    AcquireSRWLockExclusive(&g->frameLock);
    g->frame = f;
    ReleaseSRWLockExclusive(&g->frameLock);
    g->original(viewport, edx, drawn);
}

// The game viewport's projection is rebuilt each frame from the camera's FOV,
// near and far, right after its camera is set (RVA 0x846050 calls the setter,
// then Perspective through 0x4f8250), so the near plane first person asked for
// in that setter holds for the frame it draws.
void __fastcall PerspectiveDetour(void* viewport, void* edx, float fov, float aspect, float nearZ, float farZ) {
    if (IsGameViewport(static_cast<const std::uint8_t*>(viewport))) {
        const float nearClip = g->extras.firstPerson->NearClip();
        if (nearClip > 0.0f && nearClip < nearZ) {
            if (!g->nearLogged.exchange(true))
                log::Line("view: first person draws the game viewport with its near plane at %.3f m, not the game's %.3f m",
                          nearClip, nearZ);
            nearZ = nearClip;
        }
    }
    g->perspective(viewport, edx, fov, aspect, nearZ, farZ);
}

}  // namespace

std::optional<Frame> LastFrame() {
    if (!g) return std::nullopt;
    AcquireSRWLockShared(&g->frameLock);
    const std::optional<Frame> f = g->frame;
    ReleaseSRWLockShared(&g->frameLock);
    return f;
}

void Install(std::uintptr_t setter, const Layout& layout, uht::view::Session& session,
             std::function<std::string()> heldBy, std::function<std::string()> online, bool zoomCompensation,
             const Extras& extras) {
    if (extras.firstPerson && !extras.perspective)
        throw std::logic_error("first person needs the render viewport's perspective setter for its near plane");
    g = new State();
    g->layout = layout;
    g->applier = std::make_unique<uht::view::PoseApplier>(session);
    g->applier->SetZoomCompensation(zoomCompensation);
    g->heldBy = std::move(heldBy);
    g->online = std::move(online);
    g->extras = extras;
    if (extras.firstPerson)
        cameraunlock::hooks::InstallHookOrThrow(extras.perspective, reinterpret_cast<void*>(&PerspectiveDetour), reinterpret_cast<void**>(&g->perspective),
                                                "the render viewport's perspective setter");
    cameraunlock::hooks::InstallHookOrThrow(setter, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original),
                                            "the render viewport's camera setter");
}

}  // namespace uht::rage::iv::view
