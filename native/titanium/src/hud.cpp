// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game.h"
#include "titanium_math.h"
#include "view.h"

namespace uht::titanium::hud {
namespace {

namespace log = ::cameraunlock::logging;

using UpdateFn = void(__fastcall*)(void* self, void* edx, void* state, std::uint32_t dt);
using VariableFn = void*(__fastcall*)(void* self, void* edx, const void* path, float first);
// The value goes by value: a Scaleform value's interface, its type and its
// number, then two words the HUD passes as zero (set writes through the
// first when it is not).
using SetFn = void(__fastcall*)(void* self, void* edx, std::uint32_t iface, std::uint32_t type, std::uint32_t low, std::uint32_t high, std::uint32_t a,
                                std::uint32_t b);
using FlushFn = void(__fastcall*)(void* self, void* edx, std::uint32_t evenUnchanged);
using FloatingLockFn = void(__fastcall*)(void* self, void* edx, float x, float y, std::uint32_t locked);
using LockTargetFn = void(__fastcall*)(void* self, void* edx, std::uint8_t* state, std::uint32_t flag, std::uint32_t dt);

// Scaleform's value: an interface pointer, the type (3 is a number) and the number.
constexpr std::uint32_t kGfxNumber = 3;
// FEHudVariable's size: its path, the last member, ends 0x34 in (the HUD's
// elements keep theirs 0x38 apart).
constexpr std::size_t kVariableSize = 0x40;

// The path as the variable's constructor reads it: a path object whose
// second word is the text.
struct PathArg {
    const void* unused = nullptr;
    const char* text = nullptr;
};

struct Placed {
    found::Reticle reticle;
    std::string xPath, yPath;
    std::uint64_t x[kVariableSize / 8] = {};
    std::uint64_t y[kVariableSize / 8] = {};
    bool made = false, placed = false, logged = false, saidUnread = false;
};

struct State {
    found::Hud hud;
    UpdateFn update = nullptr;
    FloatingLockFn floatingLock = nullptr;
    LockTargetFn lockTarget = nullptr;
    bool markerLogged = false;
    Placed weapon, vehicle, powers;
    // The last line said about the reticles and about the lock-on markers,
    // kept apart so that the two said in one frame do not each log every frame.
    std::string reticlesSaid, markersSaid;
};

State* g = nullptr;

void Say(std::string& last, std::string_view why) {
    if (last == why) return;
    last = why;
    log::Line("hud: %s", last.c_str());
}

void Set(std::uint64_t* variable, double number) {
    std::uint32_t words[2];
    std::memcpy(words, &number, sizeof words);
    reinterpret_cast<SetFn>(game::At(g->hud.set))(variable, nullptr, 0, kGfxNumber, words[0], words[1], 0, 0);
    // Even unchanged: the game's own _y variable may have sent its value since.
    reinterpret_cast<FlushFn>(game::At(g->hud.flush))(variable, nullptr, 1);
}

void Move(Placed& p, double x, double y) {
    if (!p.made) {
        const auto make = reinterpret_cast<VariableFn>(game::At(g->hud.variable));
        const PathArg xPath{nullptr, p.xPath.c_str()}, yPath{nullptr, p.yPath.c_str()};
        make(p.x, nullptr, &xPath, 0.0f);
        make(p.y, nullptr, &yPath, 0.0f);
        p.made = true;
    }
    Set(p.x, x);
    Set(p.y, y);
}

bool Sane(const Tangents& t) { return t.across > 0 && t.down > 0 && std::isfinite(t.across) && std::isfinite(t.down); }

struct GameNumber {
    bool unset = false;
    std::optional<double> number;
};

// The number the game last gave one of its HUD variables; unset until the
// game first sets it (Scaleform's undefined, type 0).
GameNumber GameValue(std::uintptr_t variable) {
    const std::optional<std::uint32_t> type = game::Read<std::uint32_t>(variable + g->hud.value + 4);
    if (type && *type == 0) return {true, std::nullopt};
    const std::optional<double> number = game::Read<double>(variable + g->hud.value + 8);
    if (!type || *type != kGfxNumber || !number || !std::isfinite(*number)) return {};
    return {false, number};
}

// Why a reticle that is there could not be moved, "" when it was or there is none.
std::string Place(std::uintptr_t targeting, Placed& p, const view::Drawn& d, double across, double down, double left, double top) {
    const std::uintptr_t element = targeting + p.reticle.element;
    const GameNumber gy = GameValue(element + p.reticle.y);
    const GameNumber gx = p.reticle.x ? GameValue(element + p.reticle.x) : GameNumber{false, across / 2 - left};
    if (gx.unset || gy.unset) return {};
    const std::optional<double> gameX = gx.number, gameY = gy.number;
    if (!gameX || !gameY) {
        if (!p.saidUnread)
            log::Line("hud: %s's place does not read as numbers, so it is not moved", p.reticle.path.c_str());
        p.saidUnread = true;
        return p.reticle.path + "'s place does not read as numbers";
    }
    if (!d.isPosed) {
        if (p.placed) {
            Move(p, *gameX, *gameY);
            p.placed = false;
            log::Line("hud: %s back at the game's spot (%.1f, %.1f)", p.reticle.path.c_str(), *gameX, *gameY);
        }
        return {};
    }
    if (!Sane(d.cleanLens) || !Sane(d.drawnLens)) {
        Say(g->reticlesSaid, "the drawn camera's lens does not read: the reticles are put back where the game puts them");
        if (p.placed) {
            Move(p, *gameX, *gameY);
            p.placed = false;
        }
        return {};
    }
    const std::optional<ScreenPoint> at = Reprojected(d.clean, d.cleanLens, d.posed, d.drawnLens, {(*gameX + left) / across, (*gameY + top) / down});
    if (!at) {
        if (p.placed) {
            Move(p, *gameX, *gameY);
            p.placed = false;
        }
        return {};
    }
    const double x = at->x * across - left, y = at->y * down - top;
    Move(p, x, y);
    p.placed = true;
    if (!p.logged) {
        p.logged = true;
        log::Line("hud: %s moved from the game's spot (%.1f, %.1f) to (%.1f, %.1f) on a stage %.1f x %.1f units", p.reticle.path.c_str(), *gameX, *gameY,
                  x, y, across, down);
    }
#ifdef UHT_DEV_INPUT
    static ULONGLONG at2s = 0;
    const ULONGLONG now = GetTickCount64();
    if (&p == &g->powers && now - at2s >= 2000) {
        at2s = now;
        log::Line("hud probe: thread %lu; %s game (%.1f, %.1f) -> (%.1f, %.1f); stage %.1f x %.1f, left %.1f, top %.1f; tangents %.4f, %.4f drawn %.4f, %.4f",
                  GetCurrentThreadId(), p.reticle.path.c_str(), *gameX, *gameY, x, y, across, down, left, top, d.cleanLens.across, d.cleanLens.down,
                  d.drawnLens.across, d.drawnLens.down);
    }
#endif
    return {};
}

void __fastcall Update(void* self, void* edx, void* state, std::uint32_t dt) {
    g->update(self, edx, state, dt);
    const std::optional<float> across = game::Read<float>(game::At(g->hud.across));
    const std::optional<float> down = game::Read<float>(game::At(g->hud.down));
    const std::optional<float> left = game::Read<float>(game::At(g->hud.left));
    const std::optional<float> top = game::Read<float>(game::At(g->hud.top));
    if (!across || !down || !left || !top || !(*across > 0) || !(*down > 0) || !std::isfinite(*across) || !std::isfinite(*down) ||
        !std::isfinite(*left) || !std::isfinite(*top)) {
        uht::hold::Missing("crosshair", "the HUD's stage size, which the reticles are placed on, does not read");
        return;
    }
    const view::Drawn d = view::LastDrawn();
    const auto targeting = reinterpret_cast<std::uintptr_t>(self);
    std::string stuck;
    for (Placed* p : {&g->weapon, &g->vehicle, &g->powers}) {
        const std::string why = Place(targeting, *p, d, *across, *down, *left, *top);
        if (stuck.empty()) stuck = why;
    }
    if (stuck.empty()) uht::hold::Ready("crosshair");
    else uht::hold::Missing("crosshair", stuck);
}

#ifdef UHT_DEV_INPUT
void ProbeMarker(const char* which, const ScreenPoint& clean, const ScreenPoint& placed) {
    static ULONGLONG at = 0;
    static unsigned calls = 0;
    ++calls;
    const ULONGLONG now = GetTickCount64();
    if (now - at < 1000) return;
    log::Line("hud probe: %u marker placings; %s (%.3f, %.3f) -> (%.3f, %.3f)", calls, which, clean.x, clean.y, placed.x, placed.y);
    at = now;
    calls = 0;
}
#endif

// A point the targeting projected through the clean camera, where the same
// direction shows in the drawn view; the point itself when the head is off
// the view or the direction is not ahead of it.
ScreenPoint OnDrawn(const ScreenPoint& clean) {
    const view::Drawn d = view::LastDrawn();
    if (!d.isPosed) return clean;
    if (!Sane(d.cleanLens) || !Sane(d.drawnLens)) {
        Say(g->markersSaid, "the drawn camera's lens does not read: the lock-on markers are left where the game puts them");
        return clean;
    }
    const std::optional<ScreenPoint> at = Reprojected(d.clean, d.cleanLens, d.posed, d.drawnLens, clean);
    if (!at) return clean;
    if (!g->markerLogged) {
        g->markerLogged = true;
        log::Line("hud: a lock-on marker moved from (%.3f, %.3f) to (%.3f, %.3f) of the screen", clean.x, clean.y, at->x, at->y);
    }
    return *at;
}

void __fastcall FloatingLock(void* self, void* edx, float x, float y, std::uint32_t locked) {
    if (!std::isfinite(x) || !std::isfinite(y)) return g->floatingLock(self, edx, x, y, locked);
    const ScreenPoint at = OnDrawn({x, y});
#ifdef UHT_DEV_INPUT
    ProbeMarker("floating lock", {x, y}, at);
#endif
    g->floatingLock(self, edx, static_cast<float>(at.x), static_cast<float>(at.y), locked);
}

// The point is in the lock-on targeting's own state, which the game reads
// again after the HUD: it is moved for the length of the call and put back.
void __fastcall LockTarget(void* self, void* edx, std::uint8_t* state, std::uint32_t flag, std::uint32_t dt) {
    float* x = reinterpret_cast<float*>(state + g->hud.markerX);
    float* y = reinterpret_cast<float*>(state + g->hud.markerY);
    const float cleanX = *x, cleanY = *y;
    if (!std::isfinite(cleanX) || !std::isfinite(cleanY)) return g->lockTarget(self, edx, state, flag, dt);
    const ScreenPoint at = OnDrawn({cleanX, cleanY});
#ifdef UHT_DEV_INPUT
    ProbeMarker("lock target", {cleanX, cleanY}, at);
#endif
    *x = static_cast<float>(at.x);
    *y = static_cast<float>(at.y);
    g->lockTarget(self, edx, state, flag, dt);
    *x = cleanX;
    *y = cleanY;
}

void Hook(std::uint32_t rva, void* detour, void** original, const char* what) {
    const auto target = reinterpret_cast<void*>(game::At(rva));
    cameraunlock::hooks::CreateHookOrThrow(target, detour, original, what);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
    log::Line("hud: %s (%p) hooked", what, target);
}

void Prepare(Placed& p, const found::Reticle& r) {
    p.reticle = r;
    p.xPath = r.path + "._x";
    p.yPath = r.path + "._y";
}

}  // namespace

void Install(const found::Hud& hud) {
    g = new State();
    g->hud = hud;
    Prepare(g->weapon, hud.weapon);
    Prepare(g->vehicle, hud.vehicle);
    Prepare(g->powers, hud.powers);
    Hook(hud.update, reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&g->update), "FEHudTargeting's update");
    Hook(hud.floatingLock, reinterpret_cast<void*>(&FloatingLock), reinterpret_cast<void**>(&g->floatingLock), "the floating lock's placing");
    Hook(hud.lockTarget, reinterpret_cast<void*>(&LockTarget), reinterpret_cast<void**>(&g->lockTarget), "the lock target's placing");
}

}  // namespace uht::titanium::hud
