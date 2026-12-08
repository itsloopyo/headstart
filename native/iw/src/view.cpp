// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "trace.h"

namespace uht::iw::view {
namespace {

namespace log = ::cameraunlock::logging;

#ifdef _WIN64
// The local client's number in ecx; the other three argument registers are
// handed on as they came.
using DrawActiveFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
#else
using DrawActiveFn = void(__cdecl*)();
#endif

// The game's FOV setting is horizontal on a 4:3 screen: the vertical tangent
// is three quarters of its horizontal one, whatever the screen's shape.
constexpr double kFourByThree = 0.75;

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    DrawActiveFn drawActive = nullptr;
    float savedOrigin[3] = {}, savedAxes[9] = {};
    std::string lastSaid;
    bool loggedPosed = false;
#ifndef _WIN64
    // The HUD's draw worked the frame's pose out, and the 3D view's draw is next.
    bool computedEarly = false;
#endif
};

State* g = nullptr;

void Say(const char* why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", why);
}

float* Origin() { return reinterpret_cast<float*>(g->setup.scene.refdef + g->setup.scene.origin); }
float* Axes() { return reinterpret_cast<float*>(g->setup.scene.refdef + g->setup.scene.axes); }
float Tangent(std::uint32_t at) { return *reinterpret_cast<const float*>(g->setup.scene.refdef + at); }

template <class T>
std::optional<T> DvarValue(const std::optional<found::Dvar>& d) {
    if (!d) return std::nullopt;
    const auto dvar = *reinterpret_cast<const std::uintptr_t*>(d->global);
    if (!dvar) return std::nullopt;
    return *reinterpret_cast<const T*>(dvar + d->current);
}

std::string HeldBy() {
    if (DvarValue<std::int32_t>(g->setup.paused).value_or(0) != 0) return "the game is paused";
    if (const auto& life = g->setup.life) {
        const std::uintptr_t player = life->entities;
        if (!*reinterpret_cast<const std::uintptr_t*>(player + life->client)) return "the player's entity has no client (no player in the level)";
        if (*reinterpret_cast<const std::int32_t*>(player + life->health) <= 0) return "the player is dead";
    }
    return {};
}

bool Aiming() {
    const auto& s = *g->setup.sights;
#ifdef _WIN64
    const auto client = *reinterpret_cast<const std::uintptr_t*>(s.entities + s.client);
    if (!client) return false;
    return *reinterpret_cast<const float*>(client + s.adsFraction) > 0.0f;
#else
    return *reinterpret_cast<const float*>(s.playerState + s.adsFraction) > 0.0f;
#endif
}

// The free look marker, while the aim mode wants one with the sights up: on
// where a bullet along the clean view's forward lands, in the frame drawn.
void PublishMarker(const Clean& clean, const View& drawn) {
    const float opacity = g->applier->MarkerOpacity();
    if (!(opacity > 0) || !uht::view::AimMarkerDraws()) return uht::view::PublishAimMarker(false, 0, 0, 0);
    const V3 end = Add(clean.view.origin, Scale(clean.view.forward, uht::view::kAimCastCm / kCmPerUnit));
    const trace::Hit hit = trace::Line(*g->setup.trace, clean.view.origin, end);
    const V3 point = Add(clean.view.origin, Scale(Sub(end, clean.view.origin), hit.fraction));
    const std::optional<ScreenOffset> at = Project(drawn, point, clean.tanX, clean.tanY);
    if (!at) return uht::view::PublishAimMarker(false, 0, 0, 0);
    uht::view::PublishAimMarker(true, static_cast<float>(2 * at->x), static_cast<float>(-2 * at->y), opacity);
}

// The frame's pose, worked out from `clean`: the view drawn with it, or
// nothing when none applies.
std::optional<View> Compute(const Clean& clean) {
    if (const auto base = DvarValue<float>(g->setup.fov)) g->applier->SetZoomBase(*base > 0 ? *base : 0.0, "cg_fov");
    const double fovDeg = 2 * std::atan(clean.tanY / kFourByThree) / kDeg;
    Vec3 eye{};
    Rot rot{};
    ToShared(clean.view, eye, rot);
    std::function<bool()> aiming;
    if (g->setup.sights) aiming = Aiming;
    g->applier->Compute(g->setup.scene.refdef, eye, rot, fovDeg, HeldBy, g->setup.lean, aiming);
    pose::HeadPose head;
    if (!g->applier->Last(head)) return std::nullopt;
    return FromShared(eye, rot);
}

// Poses the refdef; true when it now holds the drawn view and the clean one is saved.
bool Pose() {
#ifdef _WIN64
    const bool early = false;
#else
    const bool early = g->computedEarly;
    g->computedEarly = false;
#endif
    const std::optional<Clean> clean = ReadClean();
    if (!clean) {
        Say("the refdef holds no view (its axes are not orthogonal unit vectors, or its tangents of half the FOV are not positive); the pose is held off");
        return false;
    }
    const std::optional<View> posed = early ? Drawn(clean->view) : Compute(*clean);
    if (!posed) {
        if (g->setup.marker) uht::view::PublishAimMarker(false, 0, 0, 0);
        return false;
    }
    const View& drawn = *posed;
    std::memcpy(g->savedOrigin, Origin(), sizeof g->savedOrigin);
    std::memcpy(g->savedAxes, Axes(), sizeof g->savedAxes);
    WriteView(drawn, Origin(), Axes());
    if (g->setup.marker) PublishMarker(*clean, drawn);
    if (!g->loggedPosed) {
        g->loggedPosed = true;
        log::Line("view: the first posed frame: the renderer draws the head's view, the game keeps its own");
    }
    return true;
}

void Restore() {
    std::memcpy(Origin(), g->savedOrigin, sizeof g->savedOrigin);
    std::memcpy(Axes(), g->savedAxes, sizeof g->savedAxes);
}

#ifdef _WIN64
std::uintptr_t DrawActive(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const bool posed = Pose();
    const std::uintptr_t r = g->drawActive(a, b, c, d);
    if (posed) Restore();
    return r;
}
#else
void __cdecl DrawActive() {
    const bool posed = Pose();
    g->drawActive();
    if (posed) Restore();
}

// Run as the HUD's draw starts, which places the crosshair and the points the
// HUD pins to the world: with the frame's pose worked out here, the HUD and
// the 3D view after it are placed with the same one.
void __cdecl ComputeEarly() {
    g->computedEarly = false;
    const std::optional<Clean> clean = ReadClean();
    if (!clean) return;
    Compute(*clean);
    g->computedEarly = true;
}

// Read by the detour's assembly, so plain globals.
void* g_hudDraw = nullptr;
void(__cdecl* g_computeEarly)() = &ComputeEarly;

// Every register goes back as the game set it before the original runs.
__declspec(naked) void HudDraw() {
    __asm {
        pushad
        call dword ptr [g_computeEarly]
        popad
        jmp dword ptr [g_hudDraw]
    }
}
#endif

}  // namespace

std::optional<Clean> ReadClean() {
    const std::optional<View> v = ReadView(Origin(), Axes());
    if (!v) return std::nullopt;
    Clean c;
    c.view = *v;
    c.tanX = Tangent(g->setup.scene.tanX);
    c.tanY = Tangent(g->setup.scene.tanY);
    if (!(c.tanX > 0 && c.tanY > 0 && std::isfinite(c.tanX) && std::isfinite(c.tanY))) return std::nullopt;
    return c;
}

std::optional<View> Drawn(const View& clean) {
    pose::HeadPose head;
    if (!g || !g->applier->Last(head)) return std::nullopt;
    Vec3 eye{};
    Rot rot{};
    ToShared(clean, eye, rot);
    g->applier->ApplyLast(eye, rot);
    return FromShared(eye, rot);
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InstallHookOrThrow(setup.scene.drawActive, reinterpret_cast<void*>(&DrawActive), reinterpret_cast<void**>(&g->drawActive), "the client game's draw of the 3D view");
    log::Line("view: the client game's draw of the 3D view (%p) hooked; it hands the renderer's call (%p) the refdef at %p, origin +0x%X, axes +0x%X, "
              "tangents +0x%X and +0x%X",
              reinterpret_cast<void*>(setup.scene.drawActive), reinterpret_cast<void*>(setup.scene.renderScene),
              reinterpret_cast<void*>(setup.scene.refdef), setup.scene.origin, setup.scene.axes, setup.scene.tanX, setup.scene.tanY);
#ifndef _WIN64
    if (setup.hudDraw) {
        cameraunlock::hooks::InstallHookOrThrow(*setup.hudDraw, reinterpret_cast<void*>(&HudDraw), &g_hudDraw, "the client game's draw of the HUD");
        log::Line("view: the client game's draw of the HUD (%p) hooked; the frame's pose is worked out as it starts, before the 3D view's draw",
                  reinterpret_cast<void*>(*setup.hudDraw));
    }
#endif
}

}  // namespace uht::iw::view
