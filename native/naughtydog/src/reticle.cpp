// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <mutex>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game_screen.h"
#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

// The reticle last placed on this thread, as its index in hudReturns, and whether it was moved; the same widget
// hands that place to its layout next, from the matching index in placeReturns.
thread_local std::ptrdiff_t t_reticleSite = -1;
thread_local bool t_reticleMoved = false;

// The HUD's reticle goes where the clean aim meets the world, as far out as the frame's aim probe found, seen in
// the drawn view. The canvas is (2 centre) * scale, and its place is taken to the picture's only while the canvas,
// the picture and the window are one shape (ReticleOnCanvas, nd_math.h CanvasUnsettled).
// A frame whose probe did not run leaves the reticle where the game puts it, and holds the head pose (view.cpp) until it runs again.
void MoveReticle(float* p) {
    FrameView v;
    {
        std::lock_guard<std::mutex> lock(g->viewLock);
        v = g->view;
    }
    if (!v.posed || !v.aimRead) return;
    const found::Reticle& r = g->reticle;
    const double width = 2.0 * r.centreX * r.scale, height = 2.0 * r.centreY * r.scale;
    const float before[2] = {p[0], p[1]};
    if (!ReprojectOnCanvas(v.clean, v.drawn, v.m00, v.m11, v.aimMetres, width, height, p)) return;
    const std::uint64_t now = GetTickCount64();
    std::uint64_t last = g->reticleLoggedAt.load();
    if ((!g->loggedReticle.exchange(true) || now - last > kReticleLogMs) && g->reticleLoggedAt.compare_exchange_strong(last, now)) {
        char aim[64];
        if (std::isfinite(v.aimMetres)) std::snprintf(aim, sizeof(aim), "meets something %.2f m out", v.aimMetres);
        else std::snprintf(aim, sizeof(aim), "meets nothing within %.0f m", v.aimReach);
        log::Line("reticle: the aim %s; moved from (%.1f %.1f) to (%.1f %.1f) on the %.0f x %.0f canvas; eye moved (%.3f %.3f %.3f) m", aim,
                  before[0], before[1], p[0], p[1], width, height, v.drawn.pos.x - v.clean.pos.x, v.drawn.pos.y - v.clean.pos.y,
                  v.drawn.pos.z - v.clean.pos.z);
    }
}

}  // namespace

// The camera's aim probe, cast again along the clean view's direction on this frame: how far ahead it met
// something, infinity for nothing; false when it did not run.
bool AimDistance(const cast::Settings& aim, const Camera& clean, double& metres) {
    const V3 from = clean.pos + clean.dir * aim.start;
    cast::Answer& a = g->castAnswer;
    g->caster->Cast(aim, from, from + clean.dir * aim.length, aim.radius, 1, a);
    if (!a.ran) return false;
    metres = a.hits.empty() ? std::numeric_limits<double>::infinity() : aim.start + a.hits[0].fraction * aim.length;
    return true;
}

// The ray starts where the game's camera is as the game asks for it. The eye is put where it was from the game's
// camera on the last frame drawn, turned to the ray's own level heading, so it keeps step with the camera as it moves
// and turns. A ray so nearly straight up or down that it has no heading is left where the game starts it.
void* __fastcall ShotRay(const void* place, std::uint8_t* out) {
    void* r = g->shotRay(place, out);
    if (g->failed) return r;
    FrameView v;
    {
        std::lock_guard<std::mutex> lock(g->viewLock);
        v = g->view;
    }
    const float* d = reinterpret_cast<const float*>(out + g->shotDirection);
    float heading[4];
    const bool fromEye = v.posed && v.fromEye && LevelHeading(V3{d[0], d[1], d[2]}, heading);
    if (fromEye != g->shotFromEye.exchange(fromEye))
        log::Line(fromEye ? "first person: the game aims through the reticle from the eye" : "first person: the game aims through the reticle from its own camera");
    if (!fromEye) return r;
    const V3 ahead{heading[0], heading[1], heading[2]};
    const V3 right = Cross(ahead, V3{0, 1, 0});
    const V3 by = ahead * v.eyeAhead + right * v.eyeRight + V3{0, v.eyeUp, 0};
    float* origin = reinterpret_cast<float*>(out + g->shotOrigin);
    origin[0] += static_cast<float>(by.x);
    origin[1] += static_cast<float>(by.y);
    origin[2] += static_cast<float>(by.z);
    return r;
}

float* __fastcall ReticleOnCanvas(const void* place, float* out) {
    float* r = g->canvas(place, out);
    t_reticleSite = -1;
    const auto from = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto site = std::find(g->hudReturns.begin(), g->hudReturns.end(), from);
    if (site == g->hudReturns.end()) return r;
    t_reticleSite = site - g->hudReturns.begin();
    t_reticleMoved = false;
    if (g->failed || g->reticleFailed) return r;
    // Checked at each place the HUD asks for, the head posed or held, so the hold is renewed while the shapes
    // differ and lets go once they agree or the HUD stops asking. Whether it asks while the reticle is hidden
    // was not seen.
    const found::Reticle& k = g->reticle;
    double screenW = 0, screenH = 0;
    screen::GameWindowSize(screenW, screenH);
    if (const std::string why = CanvasUnsettled(2.0 * k.centreX * k.scale, 2.0 * k.centreY * k.scale,
                                                g->pictureShape.load(std::memory_order_relaxed), screenW, screenH);
        !why.empty()) {
        hold::HoldBriefly("crosshair", why);
        return r;
    }
    const float before[2] = {out[0], out[1]};
    try {
        MoveReticle(out);
    } catch (const std::exception& e) {
        g->reticleFailed = true;
        log::Line("FATAL: view: moving the reticle threw, so it is left where the game puts it from here: %s", e.what());
    }
    t_reticleMoved = out[0] != before[0] || out[1] != before[1];
    return r;
}

// A reticle widget drawn through its offscreen layer and moved off the place the game gave it shows a black shape in
// its box that is not the reticle; drawn without the layer it shows the reticle alone. So a moved reticle loses the
// layer flag, and gets it back once it is placed where the game put it.
void* __fastcall ReticlePlaced(std::uint8_t* layout, const float* place) {
    void* r = g->place(layout, place);
    const auto from = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto site = std::find(g->placeReturns.begin(), g->placeReturns.end(), from);
    if (site == g->placeReturns.end()) return r;
    const bool moved = t_reticleSite == site - g->placeReturns.begin() && t_reticleMoved;
    t_reticleSite = -1;
    const found::Reticle& k = g->reticle;
    std::uint8_t* widget = layout - k.layoutAt;
    auto* flags = reinterpret_cast<volatile char*>(widget + k.layerFlag);
    const std::uintptr_t type = *reinterpret_cast<const std::uintptr_t*>(widget);
    std::lock_guard<std::mutex> lock(g->layerLock);
    const auto at = std::find_if(g->unlayered.begin(), g->unlayered.end(), [&](const Unlayered& u) { return u.widget == widget; });
    if (moved && (*flags & k.layerBit)) {
        // The game may lay the flag back on a widget already taken off its layer.
        _InterlockedAnd8(flags, static_cast<char>(~k.layerBit));
        if (at == g->unlayered.end()) g->unlayered.push_back({widget, type});
        else at->type = type;
        if (!g->loggedUnlayered.exchange(true))
            log::Line("reticle: the moved reticle widget at %p is drawn without its offscreen layer", static_cast<void*>(widget));
    } else if (!moved && at != g->unlayered.end()) {
        // A widget freed while off its layer can leave its address to another; only the same kind gets the flag back.
        if (at->type == type) _InterlockedOr8(flags, static_cast<char>(k.layerBit));
        g->unlayered.erase(at);
        if (!g->loggedLayered.exchange(true))
            log::Line("reticle: the reticle widget at %p is back where the game put it and is drawn through its offscreen layer again",
                      static_cast<void*>(widget));
    }
    return r;
}

}  // namespace uht::nd::view
