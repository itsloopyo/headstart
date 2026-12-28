// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_reticle.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_projection.h"
#include "creation_detour.h"
#include "creation_eyes.h"
#include "creation_view.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::reticle {
namespace {

namespace log = cameraunlock::logging;

// Room for Scaleform's GFx::Value: its members before the type, and a
// payload of up to 16 bytes after the number's start. Where the type and the
// number sit is read off the game's GetVariable callers
// (code::FindMovieVariables; +8 and +0x10 on Skyrim SE 1.7.104).
constexpr std::size_t kValueBytes = 0x40;
// The type a number value has and the bit a managed value's type carries,
// as CommonLibSSE numbers them.
constexpr std::uint32_t kNumber = 3;
constexpr std::uint32_t kManaged = 0x40;

using AdvanceFn = std::uint64_t (*)(void*, std::uint64_t, std::uint64_t, std::uint64_t);
using SetVariableFn = bool (*)(void*, const char*, const void*, std::uint32_t);
using GetVariableFn = bool (*)(void*, void*, const char*);
using ReleaseFn = void (*)(void*, void*, void*);

struct Moved {
    std::string x, y;
    bool have = false;
    double lastDx = 0, lastDy = 0;
};

struct State {
    profile::Reticle cfg;
    std::string clipXPath, clipYPath;  // cfg.clip + "._x" and "._y", built once
    std::uint64_t movieAt = 0;
    code::MovieVariables variables;
    ReleaseFn release = nullptr;
    std::uintptr_t menuVtable = 0;
    AdvanceFn original = nullptr;
    bool baseline = false;
    double clipX = 0, clipY = 0, stageW = 0, stageH = 0;
    bool moved = false;
    std::vector<Moved> beside;
    bool loggedFirst = false;
};

State* g = nullptr;
const cameraunlock::memory::ProcessMemory g_mem;

// A GFx::Value for the game to fill or read, zeroed but for its type.
struct Value {
    alignas(16) std::uint8_t bytes[kValueBytes] = {};
    explicit Value(std::uint32_t type) { std::memcpy(bytes + g->variables.typeAt, &type, sizeof(type)); }
    std::uint32_t Type() const {
        std::uint32_t type;
        std::memcpy(&type, bytes + g->variables.typeAt, sizeof(type));
        return type;
    }
    double Number() const {
        double number;
        std::memcpy(&number, bytes + g->variables.numberAt, sizeof(number));
        return number;
    }
    void SetNumber(double number) { std::memcpy(bytes + g->variables.numberAt, &number, sizeof(number)); }
    void* Field(std::int64_t at) const {
        void* p;
        std::memcpy(&p, bytes + at, sizeof(p));
        return p;
    }
};

bool Get(void* movie, const std::string& path, double& out) {
    const std::uintptr_t vt = g_mem.Ptr(reinterpret_cast<std::uintptr_t>(movie));
    const auto fn = reinterpret_cast<GetVariableFn>(g_mem.Ptr(vt + g->variables.getSlot * 8));
    Value v(0);
    const bool found = fn(movie, v.bytes, path.c_str());
    // A managed value is one the movie holds a reference for, let go here as
    // the game's own callers do.
    if (v.Type() & kManaged) {
        g->release(v.Field(g->variables.release.interfaceAt), v.bytes, v.Field(g->variables.release.objectAt));
        return false;
    }
    if (!found || v.Type() != kNumber) return false;
    out = v.Number();
    return true;
}

bool Set(void* movie, const std::string& path, double number) {
    const std::uintptr_t vt = g_mem.Ptr(reinterpret_cast<std::uintptr_t>(movie));
    const auto fn = reinterpret_cast<SetVariableFn>(g_mem.Ptr(vt + g->variables.setSlot * 8));
    Value v(kNumber);
    v.SetNumber(number);
    return fn(movie, path.c_str(), v.bytes, 0);
}

void Baseline(void* movie) {
    if (!Get(movie, g->clipXPath, g->clipX) || !Get(movie, g->clipYPath, g->clipY) ||
        !Get(movie, "Stage.width", g->stageW) || !Get(movie, "Stage.height", g->stageH) || g->stageW < 1 || g->stageH < 1)
        return;
    g->baseline = true;
    log::Line("reticle: %s at (%.1f, %.1f) on a stage of %.0f x %.0f", g->cfg.clip.c_str(), g->clipX, g->clipY, g->stageW,
              g->stageH);
}

// A clip beside the crosshair: whatever the game wrote, less what was added
// last frame, plus this frame's offset.
void MoveBeside(void* movie, Moved& m, double dx, double dy) {
    double x = 0, y = 0;
    if (!Get(movie, m.x, x) || !Get(movie, m.y, y)) return;
    const double baseX = m.have ? x - m.lastDx : x;
    const double baseY = m.have ? y - m.lastDy : y;
    if (!Set(movie, m.x, baseX + dx) || !Set(movie, m.y, baseY + dy)) return;
    m.lastDx = dx;
    m.lastDy = dy;
    m.have = dx != 0 || dy != 0;
}

std::uint64_t AdvanceDetour(void* menu, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    const std::uint64_t result = g->original(menu, a, b, c);
    const auto self = reinterpret_cast<std::uintptr_t>(menu);
    if (g_mem.Ptr(self) != g->menuVtable) return result;
    void* movie = reinterpret_cast<void*>(g_mem.Ptr(self + g->movieAt));
    if (!movie) return result;
    if (!g->baseline) Baseline(movie);
    if (!g->baseline) return result;

    if (eyes::Inside()) {
        // The headset has a mark of its own on what is aimed at.
        g->moved = Set(movie, g->clipXPath, g->clipX - 2 * g->stageW);
        for (Moved& m : g->beside) MoveBeside(movie, m, 0, 0);
        return result;
    }
    const view::Shot s = view::LastShot();
    double nx = 0, ny = 0;
    const bool on = s.valid && AimOnView(s.clean, s.view, s.orientation, s.right, s.top, nx, ny);
    if (!on && !g->moved) return result;
    const double dx = on ? nx * g->stageW / 2 : 0;
    const double dy = on ? -ny * g->stageH / 2 : 0;
    Set(movie, g->clipXPath, g->clipX + dx);
    Set(movie, g->clipYPath, g->clipY + dy);
    g->moved = on;
    for (Moved& m : g->beside) MoveBeside(movie, m, dx, dy);
    if (on && !g->loggedFirst && (std::abs(dx) > 1 || std::abs(dy) > 1)) {
        g->loggedFirst = true;
        log::Line("reticle: crosshair moved %.1f, %.1f stage units onto the clean aim", dx, dy);
    }
    return result;
}

using ScopeInitFn = void* (*)(void*, void*);
using ScopeApplyFn = void (*)(void*);
using UpdateFn = void (*)(void*);

double& Field(std::uint8_t* scope, std::uint64_t info, std::uint64_t field) {
    return *reinterpret_cast<double*>(scope + info + field);
}

struct Display {
    profile::ReticleDisplay cfg;
    code::Scope scope;
    code::DisplayFields fields;
    std::uint64_t clipAt = 0;
    std::uintptr_t vtable = 0;
    ScopeInitFn init = nullptr;
    ScopeApplyFn apply = nullptr;
    UpdateFn original = nullptr;
    bool stretched = false;
    double baseX = 0, baseY = 0;
    bool haveBase = false;
    bool moved = false;
    bool loggedFirst = false;
};
Display* d = nullptr;

// The HUD movie's half-width in stage units: stretched across the window it
// stays the authored half; scaled uniformly by height it widens past it above
// the authored aspect (fallout-4-headtracking src/hooks/crosshair_layout.cpp).
double HalfWidth(double shape) {
    const double authored = d->cfg.stageWidth / 2;
    if (d->stretched || shape <= 0) return authored;
    return std::fmax(authored, d->cfg.stageHeight / 2 * shape);
}

double ShapeOf(const view::Shot& s) { return s.top > 0 ? s.right / s.top : 0; }

void DisplayDetour(void* self) {
    d->original(self);
    const auto at = reinterpret_cast<std::uintptr_t>(self);
    if (g_mem.Ptr(at) != d->vtable) return;
    const view::Shot s = view::LastShot();
    double nx = 0, ny = 0;
    // The headset has a mark of its own on what is aimed at, and the game's goes off its screen.
    const bool inside = eyes::Inside();
    const bool on = !inside && s.valid && AimOnView(s.clean, s.view, s.orientation, s.right, s.top, nx, ny);
    const double dx = inside ? -4 * HalfWidth(eyes::Shape()) : on ? nx * HalfWidth(ShapeOf(s)) : 0;
    const double dy = on ? -ny * d->cfg.stageHeight / 2 : 0;
    const bool want = std::abs(dx) > 0.01 || std::abs(dy) > 0.01;
    if (!want && !d->moved) return;

    alignas(16) std::uint8_t scope[kScopeBytes] = {};
    d->init(scope, reinterpret_cast<void*>(at + d->clipAt));
    const code::DisplayFields& f = d->fields;
    const std::uint64_t current = d->scope.currentAt, pending = d->scope.pendingAt;
    const double xScale = Field(scope, current, f.xScaleAt), yScale = Field(scope, current, f.yScaleAt);
    // The init reports the position as last written, so the authored one is
    // only taken while the clip sits untouched; a zero scale is a clip the
    // init did not find.
    if (!d->moved && xScale != 0 && yScale != 0) {
        d->baseX = Field(scope, current, f.xAt);
        d->baseY = Field(scope, current, f.yAt);
        if (!d->haveBase)
            log::Line("reticle: %s crosshair authored at %.2f, %.2f, scale %.1f, %.1f", d->cfg.className.c_str(), d->baseX,
                      d->baseY, xScale, yScale);
        d->haveBase = true;
    }
    if (!d->haveBase) return;
    Field(scope, pending, f.xAt) = d->baseX + dx;
    Field(scope, pending, f.yAt) = d->baseY + dy;
    *reinterpret_cast<std::uint16_t*>(scope + d->scope.flagsAt) |= code::kDisplayX | code::kDisplayY;
    d->apply(scope);
    d->moved = want;
    if (on && !d->loggedFirst && (std::abs(dx) > 1 || std::abs(dy) > 1)) {
        d->loggedFirst = true;
        log::Line("reticle: crosshair moved %.1f, %.1f stage units onto the clean aim", dx, dy);
    }
}

// The hit marker: the last impact the player caused, from the event sink,
// and the marker's own update moving it by the DisplayInfo scope `d` found.
struct Hit {
    profile::HitMarker cfg;
    code::EventSink sink;
    std::uintptr_t markerVtable = 0;
    using ProcessFn = std::uint64_t (*)(void*, void*, void*);
    using CauseFn = void* (*)(void*);
    ProcessFn process = nullptr;
    CauseFn cause = nullptr;
    UpdateFn original = nullptr;
    std::mutex lock;
    double impact[3] = {};
    bool haveImpact = false;
    ULONGLONG impactAt = 0;  // GetTickCount64 when it landed
    std::uintptr_t marker = 0;
    double baseX = 0, baseY = 0;
    bool haveBase = false;
    bool moved = false;
    bool loggedImpact = false, loggedMove = false;
};
Hit* h = nullptr;

// How long an impact places the marker: the marker's own flash is shorter, so
// a later flash whose event has not come through yet is not put on an old hit.
constexpr ULONGLONG kImpactHoldMs = 1500;

std::uint64_t ProcessDetour(void* sink, void* event, void* source) {
    const std::uint64_t result = h->process(sink, event, source);
    // The game's own accessor, which ProcessEvent itself just ran on this
    // event; the player is the object the sink sits in.
    const auto player = reinterpret_cast<std::uintptr_t>(sink) - h->sink.offset;
    if (!event || reinterpret_cast<std::uintptr_t>(h->cause(event)) != player) return result;
    float p[3];
    // A hit with no location (all zero) is not placed at the world's origin.
    if (!g_mem.Read(reinterpret_cast<std::uintptr_t>(event) + h->cfg.impactAt, p, sizeof(p)) || !std::isfinite(p[0]) ||
        !std::isfinite(p[1]) || !std::isfinite(p[2]) || (p[0] == 0 && p[1] == 0 && p[2] == 0))
        return result;
    std::lock_guard<std::mutex> guard(h->lock);
    for (int k = 0; k < 3; ++k) h->impact[k] = p[k];
    h->haveImpact = true;
    h->impactAt = GetTickCount64();
    if (!h->loggedImpact) {
        h->loggedImpact = true;
        log::Line("reticle: the player's first hit landed at %.1f %.1f %.1f", p[0], p[1], p[2]);
    }
    return result;
}

void MarkerDetour(void* self) {
    h->original(self);
    const auto at = reinterpret_cast<std::uintptr_t>(self);
    if (g_mem.Ptr(at) != h->markerVtable) return;
    const view::Shot s = view::LastShot();
    double impact[3];
    bool have = false;
    {
        std::lock_guard<std::mutex> guard(h->lock);
        have = h->haveImpact && GetTickCount64() - h->impactAt < kImpactHoldMs;
        for (int k = 0; k < 3; ++k) impact[k] = h->impact[k];
    }
    double dx = 0, dy = 0;
    if (have && s.valid) {
        double fromView[3], fromClean[3];
        for (int k = 0; k < 3; ++k) fromView[k] = impact[k] - s.view.t[k], fromClean[k] = impact[k] - s.clean.t[k];
        double vx = 0, vy = 0, cx = 0, cy = 0;
        if (s.panel) {
            if (ProjectBetween(s.panel->at, s.orientation, s.panel->edges.data(), fromView, vx, vy)) {
                dx = vx * HalfWidth(eyes::Shape());
                dy = -vy * d->cfg.stageHeight / 2;
            }
        } else if (ProjectDirection(s.view, s.orientation, s.right, s.top, fromView, vx, vy) &&
            ProjectDirection(s.clean, s.orientation, s.right, s.top, fromClean, cx, cy)) {
            dx = (vx - cx) * HalfWidth(ShapeOf(s));
            dy = -(vy - cy) * d->cfg.stageHeight / 2;
        }
    }
    const bool want = std::abs(dx) > 0.01 || std::abs(dy) > 0.01;
    if (at != h->marker) {
        h->marker = at;
        h->haveBase = false;
        h->moved = false;
    }
    if (!want && !h->moved) return;

    // The marker object is its own FX target, as the fleet mod hands it to the
    // scope (fallout-4-headtracking src/hooks/hit_marker_hook.cpp UpdateMarker).
    alignas(16) std::uint8_t scope[kScopeBytes] = {};
    d->init(scope, self);
    const code::DisplayFields& f = d->fields;
    const std::uint64_t current = d->scope.currentAt, pending = d->scope.pendingAt;
    if (!h->moved && Field(scope, current, f.xScaleAt) != 0 && Field(scope, current, f.yScaleAt) != 0) {
        h->baseX = Field(scope, current, f.xAt);
        h->baseY = Field(scope, current, f.yAt);
        h->haveBase = true;
    }
    if (!h->haveBase) return;
    Field(scope, pending, f.xAt) = h->baseX + dx;
    Field(scope, pending, f.yAt) = h->baseY + dy;
    *reinterpret_cast<std::uint16_t*>(scope + d->scope.flagsAt) |= code::kDisplayX | code::kDisplayY;
    d->apply(scope);
    h->moved = want;
    if (want && !h->loggedMove && (std::abs(dx) > 1 || std::abs(dy) > 1)) {
        h->loggedMove = true;
        log::Line("reticle: hit marker moved %.1f, %.1f stage units onto the hit on the drawn view", dx, dy);
    }
}

}  // namespace

void InstallHitMarker(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::HitMarker& cfg, int updateSlot, const code::EventSink& sink) {
    if (!d) throw std::runtime_error("[hit_marker] needs the [reticle_display] crosshair's scope installed first");
    h = new Hit{cfg, sink};
    const auto rtti = FindRtti(mem, map, cfg.className);
    if (!rtti) throw std::runtime_error("[hit_marker] class " + cfg.className + " has no vtable in the module");
    h->markerVtable = rtti->vtable;
    const std::uintptr_t fn = mem.Ptr(rtti->vtable + updateSlot * 8);
    if (!map.InCode(fn))
        throw std::runtime_error("[hit_marker] " + cfg.className + " slot " + std::to_string(updateSlot) + " is not code");
    h->cause = reinterpret_cast<Hit::CauseFn>(map.base + sink.cause);
    Hook(map.base + sink.process, reinterpret_cast<void*>(&ProcessDetour), &h->process, (cfg.sink + "'s " + cfg.event + " sink").c_str());
    Hook(fn, reinterpret_cast<void*>(&MarkerDetour), &h->original, (cfg.className + "'s per-frame virtual").c_str());
    log::Line("reticle: hit marker %s slot %d at RVA 0x%llx; %s takes %s at +0x%X, ProcessEvent RVA 0x%X, cause RVA 0x%X, "
              "impact at +0x%llX",
              cfg.className.c_str(), updateSlot, static_cast<unsigned long long>(fn - map.base), cfg.sink.c_str(),
              cfg.event.c_str(), sink.offset, sink.process, sink.cause, static_cast<unsigned long long>(cfg.impactAt));
}

void InstallDisplay(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::ReticleDisplay& cfg, const code::Scope& scope,
                    const code::DisplayFields& fields, int updateSlot, std::uint64_t clipAt, bool hudStretched) {
    d = new Display{cfg, scope, fields, clipAt};
    const auto rtti = FindRtti(mem, map, cfg.className);
    if (!rtti) throw std::runtime_error("[reticle_display] class " + cfg.className + " has no vtable in the module");
    d->vtable = rtti->vtable;
    const std::uintptr_t fn = mem.Ptr(rtti->vtable + updateSlot * 8);
    if (!map.InCode(fn))
        throw std::runtime_error("[reticle_display] " + cfg.className + " slot " + std::to_string(updateSlot) + " is not code");
    d->init = reinterpret_cast<ScopeInitFn>(map.base + scope.init);
    d->apply = reinterpret_cast<ScopeApplyFn>(map.base + scope.apply);
    d->stretched = hudStretched;
    Hook(fn, reinterpret_cast<void*>(&DisplayDetour), &d->original, (cfg.className + "'s per-frame virtual").c_str());
    log::Line("reticle: detoured %s slot %d at RVA 0x%llx; clip at +0x%llX, DisplayInfo scope init RVA 0x%X and apply RVA "
              "0x%X (current +0x%llX, pending +0x%llX, flags +0x%llX; x +0x%llX, y +0x%llX, scales +0x%llX and +0x%llX); "
              "the HUD movie is %s",
              cfg.className.c_str(), updateSlot, static_cast<unsigned long long>(fn - map.base),
              static_cast<unsigned long long>(clipAt), scope.init, scope.apply, static_cast<unsigned long long>(scope.currentAt),
              static_cast<unsigned long long>(scope.pendingAt), static_cast<unsigned long long>(scope.flagsAt),
              static_cast<unsigned long long>(fields.xAt), static_cast<unsigned long long>(fields.yAt),
              static_cast<unsigned long long>(fields.xScaleAt), static_cast<unsigned long long>(fields.yScaleAt),
              hudStretched ? "stretched to the window" : "scaled uniformly");
}

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::Reticle& cfg, int messageSlot, std::uint64_t movieAt,
             const code::MovieVariables& variables) {
    if (variables.typeAt < 0 || variables.typeAt % 4 != 0 || variables.numberAt < variables.typeAt + 4 || variables.numberAt % 8 != 0 ||
        static_cast<std::size_t>(variables.numberAt) + 16 > kValueBytes)
        throw std::runtime_error("[reticle] a GFx::Value with its type at +" + std::to_string(variables.typeAt) + " and its number at +" +
                                 std::to_string(variables.numberAt) + " does not fit the backend's value");
    const code::ValueRelease& r = variables.release;
    for (const std::int64_t at : {r.interfaceAt, r.objectAt})
        if (at < 0 || at % 8 != 0 || static_cast<std::size_t>(at) + 8 > kValueBytes)
            throw std::runtime_error("[reticle] the value release reads a field at +" + std::to_string(at) + ", outside the backend's value");
    if (!map.InCode(map.base + r.fn)) throw std::runtime_error("[reticle] the value release is not code");
    g = new State{cfg, cfg.clip + "._x", cfg.clip + "._y", movieAt, variables, reinterpret_cast<ReleaseFn>(map.base + r.fn)};
    const auto rtti = FindRtti(mem, map, cfg.menu);
    if (!rtti) throw std::runtime_error("[reticle] menu " + cfg.menu + " has no vtable in the module");
    g->menuVtable = rtti->vtable;
    const std::uintptr_t fn = mem.Ptr(rtti->vtable + static_cast<std::size_t>(messageSlot) * 8);
    if (!map.InCode(fn)) throw std::runtime_error("[reticle] " + cfg.menu + " slot " + std::to_string(messageSlot) + " is not code");
    for (const std::string& p : cfg.beside) g->beside.push_back({p + "._x", p + "._y"});

    Hook(fn, reinterpret_cast<void*>(&AdvanceDetour), &g->original, (cfg.menu + "'s message handler").c_str());
    log::Line("reticle: detoured %s slot %d at RVA 0x%llx, movie view at +0x%llX (SetVariable slot %d, GetVariable slot %d, a "
              "value's type at +0x%llX and number at +0x%llX, release RVA 0x%X); %s and %zu beside it",
              cfg.menu.c_str(), messageSlot, static_cast<unsigned long long>(fn - map.base),
              static_cast<unsigned long long>(movieAt), variables.setSlot, variables.getSlot,
              static_cast<unsigned long long>(variables.typeAt), static_cast<unsigned long long>(variables.numberAt), r.fn, cfg.clip.c_str(),
              cfg.beside.size());
}

}  // namespace uht::creation::reticle
