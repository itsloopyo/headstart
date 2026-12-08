// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "cdc_math.h"
#include "view.h"

namespace uht::cdc::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using UpdateFn = std::uintptr_t(__fastcall*)(void* self, void* edx, float dt);
using AimFn = float(__fastcall*)(void* self, void* edx);
using RectFn = float*(__fastcall*)(void* movie, void* edx, float* out);
using SetVariableFn = void(__fastcall*)(void* movie, void* edx, const char* path, const void* value);

#ifdef UHT_DEV_INPUT
constexpr unsigned long long kLogMs = 1000;
#else
constexpr unsigned long long kLogMs = 60000;
#endif

struct State {
    found::Reticle r;
    found::Trace trace;
    UpdateFn update = nullptr;
    bool placed = false;
    bool checked = false;
    std::string lastSaid;
    unsigned long long loggedAt = 0;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("reticle: %s", g->lastSaid.c_str());
}

template <class Fn>
Fn Slot(const void* object, std::uint32_t slot) {
    return *reinterpret_cast<const Fn*>(*static_cast<const std::uintptr_t*>(object) + slot);
}

// A GFx number value laid out as discovery read it; the rest of it zero.
void Set(void* movie, const char* path, double value) {
    alignas(8) unsigned char v[found::kGfxValueBytes] = {};
    std::memcpy(v + g->r.gfxType, &g->r.gfxNumberType, sizeof(std::uint32_t));
    std::memcpy(v + g->r.gfxNumber, &value, sizeof value);
    Slot<SetVariableFn>(movie, g->r.setVariableSlot)(movie, nullptr, path, v);
}

// The movie's stage units across the whole screen, x and y: its stage size
// over the fraction of it the screen shows.
bool StageUnits(void* movie, double& x, double& y) {
    alignas(16) float stage[4] = {}, visible[4] = {};
    reinterpret_cast<RectFn>(g->r.stageSize)(movie, nullptr, stage);
    Slot<RectFn>(movie, g->r.visibleRectSlot)(movie, nullptr, visible);
    for (const float v : {stage[0], stage[1], visible[0], visible[1]})
        if (!(std::isfinite(v) && v > 0)) {
            Say("the crosshair movie's stage reads " + std::to_string(stage[0]) + " x " + std::to_string(stage[1]) + ", visible " +
                std::to_string(visible[0]) + " x " + std::to_string(visible[1]) + ": the crosshair is not moved");
            return false;
        }
    x = stage[0] / visible[0];
    y = stage[1] / visible[1];
    return true;
}

// Once: the movie sets variables and reads its visible rect with
// ScaleformMovieInstance's own members, or is a child movie whose chain of
// parents ends in one, and that movie's GFx movie's SetVariable is the one
// Scaleform's error text names.
bool Checked(void* movie) {
    if (g->checked) return true;
    const void* m = movie;
    for (int depth = 0; m && depth < 8; ++depth) {
        const std::uintptr_t set = Slot<std::uintptr_t>(m, g->r.setVariableSlot), rect = Slot<std::uintptr_t>(m, g->r.visibleRectSlot);
        if (set == g->r.childSetVariable && rect == g->r.childVisibleRect) {
            m = *reinterpret_cast<void* const*>(static_cast<const std::uint8_t*>(m) + g->r.parent);
            continue;
        }
        if (set != g->r.setVariable || rect != g->r.visibleRect) {
            char b[160];
            std::snprintf(b, sizeof b, " (movie %p: +0x%X is %p and +0x%X is %p)", m, g->r.setVariableSlot, reinterpret_cast<void*>(set),
                          g->r.visibleRectSlot, reinterpret_cast<void*>(rect));
            Say(std::string("the reticle controller's movie does not set variables as a Scaleform movie or child movie does: the crosshair is not moved") + b);
            return false;
        }
        const void* gfx = *reinterpret_cast<void* const*>(static_cast<const std::uint8_t*>(m) + g->r.gfxMovie);
        if (!gfx || Slot<std::uintptr_t>(gfx, g->r.gfxSlot) != g->r.gfxSetVariable) {
            Say("the crosshair movie's GFx movie does not set variables through Scaleform's SetVariable: the crosshair is not moved");
            return false;
        }
        g->checked = true;
        log::Line("reticle: moving the crosshair movie (%p, %d parents up to a GFx movie) onto the aim", movie, depth);
        return true;
    }
    Say("the crosshair movie's parents do not end in a Scaleform movie within 8 steps: the crosshair is not moved");
    return false;
}

void Centre(void* movie) {
    uht::view::PublishAimMarker(false, 0, 0, 0);
    if (!g->placed) return;
    g->placed = false;
    Set(movie, "_root._x", 0);
    Set(movie, "_root._y", 0);
}

void Place(void* self) {
    void* movie = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(self) + g->r.movie);
    if (!movie || !Checked(movie)) return;
    const view::Frame* f = view::Current();
    if (!f || !f->posed) return Centre(movie);
    double unitsX = 0, unitsY = 0;
    if (!StageUnits(movie, unitsX, unitsY)) return Centre(movie);
    const float metres = reinterpret_cast<AimFn>(g->trace.aimCast)(self, nullptr);
    if (!(std::isfinite(metres) && metres > 0)) {
        Say("the aim cast answered " + std::to_string(metres) + " m: the crosshair is centred on frames where it does");
        return Centre(movie);
    }
    const V3 point = Add(f->clean.position, Scale(f->clean.forward, metres * g->trace.unitsPerMetre));
    if (!(f->aspect > 0)) {
        Say("the game's aspect could not be read: the crosshair is centred");
        return Centre(movie);
    }
    // The engine's own aspect, not the stage's: the frame is drawn through it
    // (measured in the rig: a 1280x720 window drew at aspect 3.53, and a head
    // turn of 24.7 degrees moved the scene 198 px, which the stage's 1.78 put
    // at 388).
    const std::optional<ScreenOffset> at = Project(f->drawn, point, f->tanHalfFov, f->aspect);
    if (!at) return Centre(movie);
    uht::view::PublishAimMarker(true, static_cast<float>(2 * at->x), static_cast<float>(-2 * at->y), f->markerOpacity);
    Set(movie, "_root._x", at->x * unitsX);
    Set(movie, "_root._y", at->y * unitsY);
    g->placed = true;
    const unsigned long long now = GetTickCount64();
    if (now - g->loggedAt >= kLogMs) {
        g->loggedAt = now;
        log::Line("reticle: aim %.2f m, offset %.4f, %.4f of the screen, stage %.1f x %.1f units", metres, at->x, at->y, unitsX, unitsY);
    }
}

std::uintptr_t __fastcall Update(void* self, void* edx, float dt) {
    const std::uintptr_t result = g->update(self, edx, dt);
    Place(self);
    return result;
}

}  // namespace

void Install(const found::Reticle& reticle, const found::Trace& trace) {
    g = new State();
    g->r = reticle;
    g->trace = trace;
    hooks::InstallHookOrThrow(reticle.update, reinterpret_cast<void*>(&Update), &g->update, "the reticle controller's update");
    log::Line("reticle: the reticle controller's update (%p) hooked; a GFx number is type %u at +0x%X, its double at +0x%X",
              reinterpret_cast<void*>(reticle.update), reticle.gfxNumberType, reticle.gfxType, reticle.gfxNumber);
}

}  // namespace uht::cdc::reticle
