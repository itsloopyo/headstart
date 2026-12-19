// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_set>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "camera_matrix.h"
#include "first_person_eye.h"
#include "steady_clock.h"

namespace uht::rage::view {
namespace {

namespace log = cameraunlock::logging;

using SetWithPrevious = void(__fastcall*)(void* viewport, const float* current, const float* previous);

// What a frame's previous camera was, for the log.
enum PreviousKind { kNone = -1, kCut, kDrawnLastFrame, kGameOwn };

#pragma warning(push)
#pragma warning(disable : 4324)  // padded: the matrices below are aligned to 16
struct State {
    ViewportLayout layout;
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::function<std::string()> heldBy;
    std::function<std::string()> online;
    std::function<bool()> aiming;
    uht::view::LeanQuery lean;
    std::function<bool()> firstPerson;
    std::optional<StepBack> stepBack;
    SetWithPrevious original = nullptr;
    std::unordered_set<void*> viewports;
    // The game viewport's last frame: the camera it was handed and the one it drew.
    void* lastViewport = nullptr;
    alignas(16) float lastClean[kMatrixFloats] = {};
    alignas(16) float lastDrawn[kMatrixFloats] = {};
    PreviousKind previousKind = kNone;
    bool onlineLogged = false;
    void* publishedViewport = nullptr;  // the first game viewport; LastFrame reads only it
    std::mutex frameLock;
    std::optional<Frame> frame;
};
#pragma warning(pop)
State* g = nullptr;

// The eye moving further than this in a frame is taken as the game cutting to
// another camera: a train or a galloping horse covers a metre in a slow one.
constexpr float kCameraCutM = 5.0f;

float EyeMovedM(const float* a, const float* b) { return std::hypot(a[12] - b[12], a[13] - b[13], a[14] - b[14]); }

bool OnThisStack(const void* p) {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const auto a = reinterpret_cast<ULONG_PTR>(p);
    return a >= low && a < high;
}

void __fastcall Detour(void* viewport, const float* current, const float* previous) {
    if (OnThisStack(viewport)) return g->original(viewport, current, previous);
    if (const std::string why = g->online(); !why.empty()) {
        if (!g->onlineLogged) {
            g->onlineLogged = true;
            log::Line("view: %s; the game's own view, untouched", why.c_str());
        }
        {
            std::lock_guard lock(g->frameLock);
            g->frame.reset();
        }
        return g->original(viewport, current, previous);
    }
    const auto* vp = static_cast<const std::uint8_t*>(viewport);
    const float scaleAcross = ProjectionScale(vp, g->layout.projection, 0);
    const float scaleUp = ProjectionScale(vp, g->layout.projection, kProjectionScaleUp);
    // No projection yet: no field of view to pose or place the reticle with.
    if (!(scaleAcross > 0.0f && scaleUp > 0.0f)) return g->original(viewport, current, previous);
    if (g->viewports.insert(viewport).second)
        log::Line("view: the game viewport at 0x%llx takes the head pose", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(viewport)));

    alignas(16) float drawn[kMatrixFloats];
    std::memcpy(drawn, current, sizeof(drawn));
    SharedView v = FromMatrix(drawn);
    const SharedView before = v;
    // Where the eye sits is the view's, not the head pose's, so neither the
    // tracking toggle nor a gate takes the step away.
    if (g->stepBack) {
        const bool cut = g->lastViewport == viewport && EyeMovedM(current, g->lastClean) > kCameraCutM;
        g->stepBack->Apply(v, g->firstPerson(), cut, uht::view::CollisionEnabled(), NowMs());
    }
    g->applier->Compute(reinterpret_cast<std::uintptr_t>(viewport), v.location, v.rotation, VerticalFovDeg(scaleUp),
                        g->heldBy, g->lean, g->aiming);
    // A view nothing moved is handed on exactly as the game made it, so its
    // clean and drawn cameras are the same bytes.
    if (std::memcmp(&before, &v, sizeof(v)) != 0) ToMatrix(v, drawn);
    if (!g->publishedViewport) g->publishedViewport = viewport;
    if (viewport == g->publishedViewport) {
        Frame f;
        std::memcpy(f.clean, current, sizeof(f.clean));
        std::memcpy(f.drawn, drawn, sizeof(f.drawn));
        f.tanX = 1.0 / scaleAcross;
        f.tanY = 1.0 / scaleUp;
        f.tick = GetTickCount64();
        std::lock_guard lock(g->frameLock);
        g->frame = f;
    }

    // The game hands the current camera as the previous one after a cut, else
    // the camera it set last frame (as it handed it, or as this hook drew it).
    // Either way the previous camera becomes what was drawn last frame. Anything
    // else (the first frame, another viewport between) keeps the game's, which
    // costs one frame of motion blur at most.
    PreviousKind kind;
    const float* drawnPrevious;
    if (previous == current) kind = kCut, drawnPrevious = drawn;
    else if (g->lastViewport == viewport && (std::memcmp(previous, g->lastClean, sizeof(g->lastClean)) == 0 ||
                                             std::memcmp(previous, g->lastDrawn, sizeof(g->lastDrawn)) == 0))
        kind = kDrawnLastFrame, drawnPrevious = g->lastDrawn;
    else kind = kGameOwn, drawnPrevious = previous;
    if (kind != g->previousKind && (kind == kGameOwn || g->previousKind == kGameOwn)) {
        static const char* const kKinds[] = {"the current one (a cut)", "the camera drawn last frame",
                                             "the game's own (not the camera handed last frame)"};
        log::Line("view: previous camera is %s", kKinds[kind]);
    }
    g->previousKind = kind;

    alignas(16) float previousCopy[kMatrixFloats];
    std::memcpy(previousCopy, drawnPrevious, sizeof(previousCopy));
    std::memcpy(g->lastClean, current, sizeof(g->lastClean));
    std::memcpy(g->lastDrawn, drawn, sizeof(g->lastDrawn));
    g->lastViewport = viewport;
    g->original(viewport, drawn, previousCopy);
}

}  // namespace

std::optional<Frame> LastFrame() {
    std::lock_guard lock(g->frameLock);
    return g->frame;
}

void Install(const CameraSetter& setter, const ViewportLayout& layout, uht::view::Session& session,
             std::function<std::string()> heldBy, std::function<std::string()> online, std::function<bool()> aiming,
             uht::view::LeanQuery lean, bool zoomCompensation, std::function<bool()> firstPerson, double stepBackCm) {
    g = new State();
    g->layout = layout;
    g->applier = std::make_unique<uht::view::PoseApplier>(session);
    g->applier->SetZoomCompensation(zoomCompensation);
    g->heldBy = std::move(heldBy);
    g->online = std::move(online);
    g->aiming = std::move(aiming);
    g->lean = lean;
    g->firstPerson = std::move(firstPerson);
    if (g->firstPerson) g->stepBack.emplace(stepBackCm, lean);
    cameraunlock::hooks::InstallHookOrThrow(setter.withPrevious, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original), "the camera setter");
}

}  // namespace uht::rage::view
