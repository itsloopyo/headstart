// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "dawn_math.h"
#include "view.h"
#include "vtable.h"

namespace uht::dawn::reticle {
namespace {

namespace log = ::cameraunlock::logging;

// Scaleform's bits for x and y in DisplayInfo's fields-set word.
constexpr std::uint16_t kSetX = 1, kSetY = 2;
// How far, in the clip's own units, localToGlobal is asked to map a step to
// read the clip's parent's axes on the stage.
constexpr float kProbeStep = 100.0f;
// A clip turned less than this is taken as not turned.
constexpr double kTurnedDeg = 1e-3;
constexpr unsigned long long kLogEveryMs = 500;

using InfoFn = void (*)(std::uintptr_t iface, std::uintptr_t data, void* info);
using LocalToGlobalFn = bool (*)(std::uintptr_t wrapper, float* x, float* y);

// Why the crosshair is left where the game put it this update.
enum class Held { NoMovie, NoView, NotRun, Turned, NoProjection, NoSize };
constexpr int kHeldKinds = 6;

struct State {
    found::Reticle r;
    found::Image image;
    std::uintptr_t moduleBase = 0;
    vtable::SlotFn original = nullptr;
    InfoFn get = nullptr, set = nullptr;
    LocalToGlobalFn localToGlobal = nullptr;
    // The movie view of the last movie vtable looked at; nothing when that
    // vtable's code is not a movie's as FindMovieView reads it.
    std::uintptr_t movieVtable = 0;
    std::optional<found::MovieView> movieView;
    ClipTrack track;
    // The clip's turn and scale as read this update.
    double rotation = 0, xScale = 0, yScale = 0;
    bool heldLogged[kHeldKinds] = {};
    std::uintptr_t loggedPlaceClip = 0;
    unsigned long long loggedHudAt = 0;
    int loggedBufferW = 0;
    double loggedUnits = 0;
};
State* g = nullptr;
std::atomic<unsigned long long> g_lastUpdate{0};
std::atomic<bool> g_hooked{false};

std::uintptr_t At(std::uintptr_t p) { return *reinterpret_cast<const std::uintptr_t*>(p); }

double InfoDouble(const std::uint8_t* info, std::size_t at) {
    double v;
    std::memcpy(&v, info + at, 8);
    return v;
}

bool HoldLogged(Held kind) { return g->heldLogged[static_cast<int>(kind)]; }

// The crosshair left where the game put it this update, for `why`: one line
// the first time each kind of reason comes up.
void Hold(Held kind, const char* why) {
    if (HoldLogged(kind)) return;
    g->heldLogged[static_cast<int>(kind)] = true;
    log::Line("reticle: %s; the crosshair is left where the game put it", why);
}

// Where the clip's parent's axes lie on the HUD's stage, and how the movie
// lies on the picture, as the game has them this update.
std::optional<HudView> ReadHud(std::uintptr_t wrapper, std::uintptr_t iface) {
    const std::uintptr_t movie = At(iface + static_cast<std::uintptr_t>(g->r.movieRoot));
    if (!movie) {
        Hold(Held::NoMovie, "the crosshair's clip is in no movie");
        return std::nullopt;
    }
    const std::uintptr_t vtable = At(movie);
    if (vtable != g->movieVtable) {
        g->movieVtable = vtable;
        g->movieView.reset();
        if (vtable <= g->moduleBase || vtable - g->moduleBase >= g->image.size) {
            log::Line("reticle: the crosshair's movie has a vtable outside the game's image");
        } else {
            std::string why;
            g->movieView = found::FindMovieView(g->image, static_cast<std::uint32_t>(vtable - g->moduleBase), why);
            if (g->movieView)
                log::Line("reticle: the HUD movie (vtable +%llX) keeps its viewport at +%X and its visible stage at +%X (%g stage units each)",
                          static_cast<unsigned long long>(vtable - g->moduleBase), g->movieView->viewport, g->movieView->visible,
                          g->movieView->visibleScale);
            else log::Line("reticle: the crosshair's movie (vtable +%llX): %s", static_cast<unsigned long long>(vtable - g->moduleBase), why.c_str());
        }
    }
    if (!g->movieView) {
        Hold(Held::NoView, "the crosshair's movie is not one whose view the backend can read");
        return std::nullopt;
    }
    // Viewport: buffer width and height, left, top, width and height.
    std::int32_t vp[6];
    float visible[4];
    std::memcpy(vp, reinterpret_cast<const void*>(movie + static_cast<std::uintptr_t>(g->movieView->viewport)), sizeof vp);
    std::memcpy(visible, reinterpret_cast<const void*>(movie + static_cast<std::uintptr_t>(g->movieView->visible)), sizeof visible);
    float ox = 0, oy = 0, xx = kProbeStep, xy = 0, yx = 0, yy = kProbeStep;
    if (!g->localToGlobal(wrapper, &ox, &oy) || !g->localToGlobal(wrapper, &xx, &xy) || !g->localToGlobal(wrapper, &yx, &yy)) {
        Hold(Held::NotRun, "localToGlobal did not run on the crosshair's clip");
        return std::nullopt;
    }
    // The clip's own axes on the stage are its parent's scaled by its own
    // scale (Shift holds a turned clip).
    const double ownX = g->xScale / 100.0, ownY = g->yScale / 100.0;
    HudView hud;
    hud.bufferWidth = vp[0];
    hud.viewportWidth = vp[4];
    hud.visibleWidth = (static_cast<double>(visible[2]) - visible[0]) * g->movieView->visibleScale;
    hud.parentX = {(xx - ox) / kProbeStep / ownX, (xy - oy) / kProbeStep / ownX};
    hud.parentY = {(yx - ox) / kProbeStep / ownY, (yy - oy) / kProbeStep / ownY};
    return hud;
}

// How far to move the clip from where the game put it to `aim`.
std::optional<StagePoint> Shift(std::uintptr_t wrapper, std::uintptr_t iface, const view::DrawnAim& aim) {
    if (!(std::fabs(g->rotation) < kTurnedDeg && g->xScale > 0 && g->yScale > 0)) {
        if (!HoldLogged(Held::Turned)) {
            const std::string why = "the crosshair's clip is turned " + std::to_string(g->rotation) + " degrees, or scaled " +
                                    std::to_string(g->xScale) + "% by " + std::to_string(g->yScale) + "%, which leaves it no size";
            Hold(Held::Turned, why.c_str());
        }
        return std::nullopt;
    }
    if (!Sized(aim.aspect)) {
        Hold(Held::NoProjection, "the camera's projection has no width or height");
        return std::nullopt;
    }
    const std::optional<HudView> hud = ReadHud(wrapper, iface);
    if (!hud) return std::nullopt;
    const std::optional<StagePoint> shift = CrosshairShift(aim.at, aim.aspect, *hud);
    if (!shift) {
        Hold(Held::NoSize, "the HUD's target, its viewport, its stage or the crosshair's parent has no size, or the parent has no area");
        return std::nullopt;
    }
    // Half the projection's height in the clip's parent's units, logged when
    // the HUD's target or that changes, at most every half second.
    const std::optional<StagePoint> up = CrosshairShift({0, 1}, aim.aspect, *hud);
    const double units = std::hypot(up->x, up->y);
    const unsigned long long now = GetTickCount64();
    const bool changed = static_cast<int>(hud->bufferWidth) != g->loggedBufferW ||
                         std::fabs(units - g->loggedUnits) > 0.01 * g->loggedUnits;
    if (changed && now - g->loggedHudAt >= kLogEveryMs) {
        g->loggedHudAt = now;
        g->loggedBufferW = static_cast<int>(hud->bufferWidth);
        g->loggedUnits = units;
        log::Line("reticle: the HUD is drawn %.0f pixels wide, the world through a projection %.3f times as wide as high, through a viewport "
                  "%.0f wide showing %.1f of its stage across; a unit of the crosshair's parent is %.4f by %.4f on the stage, so half the "
                  "projection's height is %.1f units",
                  hud->bufferWidth, aim.aspect, hud->viewportWidth, hud->visibleWidth, std::hypot(hud->parentX.x, hud->parentX.y),
                  std::hypot(hud->parentY.x, hud->parentY.y), units);
    }
    return shift;
}

void Place(std::uintptr_t self) {
    const std::uintptr_t wrapper = At(self + static_cast<std::uintptr_t>(g->r.container));
    if (!wrapper) return;
    const std::uintptr_t value = At(wrapper + static_cast<std::uintptr_t>(g->r.value));
    if (!value) return;
    const std::uintptr_t iface = At(value + static_cast<std::uintptr_t>(g->r.valueInterface));
    const std::uintptr_t data = At(value + static_cast<std::uintptr_t>(g->r.valueData));
    if (!iface || !data) return;
    alignas(16) std::uint8_t info[found::kDisplayInfoBytes] = {};
    // The clip's place, turn and scale are read each update; a place other
    // than the one the backend left is the game's own, and is kept. A clip
    // the game swaps for another is left as the backend last put it: the
    // reticle has one crosshair clip, made once.
    g->get(iface, data, info);
    g->rotation = InfoDouble(info, g->r.infoRotation);
    g->xScale = InfoDouble(info, g->r.infoXScale);
    g->yScale = InfoDouble(info, g->r.infoYScale);
    const StagePoint at{InfoDouble(info, g->r.infoX), InfoDouble(info, g->r.infoY)};
    if (ReadPlace(g->track, data, at) && data != g->loggedPlaceClip) {
        g->loggedPlaceClip = data;
        log::Line("reticle: the game puts the crosshair's clip at %.1f, %.1f in its parent", at.x, at.y);
    }
    const std::optional<view::DrawnAim> aim = view::AimOffset();
    const std::optional<StagePoint> shift = aim ? Shift(wrapper, iface, *aim) : std::nullopt;
    const std::optional<StagePoint> to = PlaceFor(g->track, shift);
    if (!to) return;
    std::memset(info, 0, sizeof info);
    std::memcpy(info + g->r.infoX, &to->x, 8);
    std::memcpy(info + g->r.infoY, &to->y, 8);
    const std::uint16_t fields = kSetX | kSetY;
    std::memcpy(info + g->r.infoFlags, &fields, sizeof fields);
    g->set(iface, data, info);
    // Scaleform keeps the place in its own precision: what it reads back is
    // what the next update compares with.
    std::memset(info, 0, sizeof info);
    g->get(iface, data, info);
    Wrote(g->track, shift.has_value(), {InfoDouble(info, g->r.infoX), InfoDouble(info, g->r.infoY)});
}

std::uintptr_t Update(std::uintptr_t self, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e) {
    const std::uintptr_t r = g->original(self, a, b, c, d, e);
    g_lastUpdate.store(GetTickCount64(), std::memory_order_relaxed);
    if (g->r.infoKnown) Place(self);
    return r;
}

}  // namespace

void Install(const found::Image& image, const found::Reticle& reticle) {
    g = new State();
    g->r = reticle;
    g->image = image;
    g->moduleBase = static_cast<std::uintptr_t>(image.pointerBase);
    g->get = reinterpret_cast<InfoFn>(g->moduleBase + reticle.getInfo);
    g->set = reinterpret_cast<InfoFn>(g->moduleBase + reticle.setInfo);
    g->localToGlobal = reinterpret_cast<LocalToGlobalFn>(g->moduleBase + reticle.localToGlobal);
    vtable::Patch(g->moduleBase, reticle.vtable, reticle.update, &Update, g->original, "the crosshair's update");
    g_hooked.store(true, std::memory_order_release);
}

bool Hooked() { return g_hooked.load(std::memory_order_acquire); }

unsigned long long LastUpdateMs() { return g_lastUpdate.load(std::memory_order_relaxed); }

}  // namespace uht::dawn::reticle
