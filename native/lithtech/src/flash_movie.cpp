// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "flash_movie.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "flash_place.h"
#include "game_screen.h"
#include "lt.h"

namespace uht::lithtech::flash {
namespace {

namespace log = ::cameraunlock::logging;

// The game code's reader of one ActionScript global, which it calls with the
// HUD movie each frame: GetVariable on the movie with a GFxValue on its own
// stack, the global's name pushed last, one stack argument (ret 4):
//   sub esp,10h; mov ecx,[esp+14h]; mov eax,[ecx]; mov eax,[eax+28h];
//   lea edx,[esp]; push edx; push offset name
constexpr std::uint8_t kReaderHead[] = {0x83, 0xEC, 0x10, 0x8B, 0x4C, 0x24, 0x14, 0x8B, 0x01, 0x8B, 0x40,
                                        static_cast<std::uint8_t>(4 * lt::fear2::movie_slot::GetVariable),
                                        0x8D, 0x14, 0x24, 0x52, 0x68};
constexpr std::size_t kReaderReach = 0x40;  // its ret 4 comes within this many bytes

using ReaderFn = std::uint32_t(__stdcall*)(void* movie);
ReaderFn g_reader = nullptr;

struct Point {
    double x = 0, y = 0;
};

// An aim the scene has not renewed for this long is gone: the scene stopped
// being drawn (a menu over it) while the HUD still is.
constexpr auto kAimLasts = std::chrono::milliseconds(250);

struct State {
    // Set once by Install, before any thread reads them.
    std::vector<std::string> watchedPaths;
    bool clip = false;
    std::string pathX, pathY;
    // The clip's parents, innermost first, up to _root: each places what it
    // holds at its _x, _y, scaled by its _xscale, _yscale.
    struct Parent {
        std::string name, x, y, xscale, yscale, rotation;
    };
    std::vector<Parent> parents;

    // Shared between the HUD reader's thread and the render thread.
    std::mutex lock;
    std::vector<std::optional<double>> watched;  // as the movie last gave them, by watchedPaths
    std::optional<ScreenPoint> aim;              // where the crosshair belongs, and when it was set
    std::chrono::steady_clock::time_point aimAt{};

    // The HUD reader's thread only. Where the game keeps the clip, and what was
    // last written over it; the buffer the next frame's values are read into.
    std::optional<Point> resting, written;
    std::vector<std::optional<double>> reading;
    bool failed = false;
    bool logged = false;  // the stage resting place is logged once
};
State g;

std::atomic<double> g_picture{0};

using SetFn = bool(__thiscall*)(void*, const char*, const lt::fear2::GfxValue*);
using GetFn = bool(__thiscall*)(void*, const char*, lt::fear2::GfxValue*);

template <class Fn>
Fn MovieSlot(void* movie, std::size_t slot) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(movie))[slot]);
}

std::optional<double> GetNumber(void* movie, const std::string& path) {
    lt::fear2::GfxValue v;
    if (!MovieSlot<GetFn>(movie, lt::fear2::movie_slot::GetVariable)(movie, path.c_str(), &v)) return std::nullopt;
    if (v.type == lt::fear2::GfxValue::Number) return v.number;
    if (v.type == lt::fear2::GfxValue::Boolean) return v.boolean ? 1.0 : 0.0;
    return std::nullopt;
}

bool SetNumber(void* movie, const std::string& path, double value) {
    lt::fear2::GfxValue v;
    v.type = lt::fear2::GfxValue::Number;
    v.number = value;
    return MovieSlot<SetFn>(movie, lt::fear2::movie_slot::SetVariable)(movie, path.c_str(), &v);
}

// Puts the clip back where the game keeps it and holds the pose until Recheck finds
// the clip placeable again.
void StandDown(void* movie, const std::string& why) {
    g.failed = true;
    if (g.written && g.resting) {
        if (!SetNumber(movie, g.pathX, g.resting->x) || !SetNumber(movie, g.pathY, g.resting->y))
            log::Line("reticle: the crosshair clip could not be put back at (%.2f, %.2f)", g.resting->x, g.resting->y);
        g.written.reset();
    }
    hold::Missing("crosshair", why);
}

// A point of the clip's parent on _root's stage: stage = x + s * point.
struct Placing {
    double x = 0, y = 0, sx = 1, sy = 1;
};

// The clip parent's placing on the stage through every parent above it, or why
// there is none (a turned parent, one scaled to nothing, one the movie lacks).
std::string Chain(void* movie, Placing& total) {
    total = Placing{};
    for (const State::Parent& parent : g.parents) {
        const auto x = GetNumber(movie, parent.x), y = GetNumber(movie, parent.y);
        const auto sx = GetNumber(movie, parent.xscale), sy = GetNumber(movie, parent.yscale);
        const auto turn = GetNumber(movie, parent.rotation);
        if (!x || !y || !sx || !sy || !turn) return "the HUD movie gives no placing for " + parent.name;
        if (std::fabs(*turn) > 0.01) return parent.name + " is turned";
        if (!(*sx > 0) || !(*sy > 0)) return parent.name + " is scaled to nothing";
        // This parent holds what the placing so far maps from.
        total.x = *x + *sx / 100 * total.x;
        total.y = *y + *sy / 100 * total.y;
        total.sx *= *sx / 100;
        total.sy *= *sy / 100;
    }
    return {};
}

// Why the crosshair resting at `centre` on the stage has no known place on the
// screen now (flash_place.h), or empty when it has; `width` and `height` are the
// window's.
std::string Unsettled(const Point& centre, double& width, double& height) {
    if (!screen::GameWindowSize(width, height)) width = height = 0;
    return StageUnsettled(centre.x, centre.y, g_picture.load(std::memory_order_relaxed), width, height);
}

// The clip rests on the frame's centre, and _root's stage is laid over the
// frame from its top-left corner, so the frame is twice the resting place on
// the stage (flash_place.h), taken back into the clip's parent through its chain.
void Place(void* movie) {
    std::optional<ScreenPoint> aim;
    {
        std::lock_guard<std::mutex> hold(g.lock);
        if (g.aim && std::chrono::steady_clock::now() - g.aimAt <= kAimLasts) aim = g.aim;
    }
    const std::optional<double> x = GetNumber(movie, g.pathX), y = GetNumber(movie, g.pathY);
    if (!x || !y) {
        // No HUD yet (a menu, a load): nothing of the clip to place or put back.
        g.written.reset();
        return;
    }
    const Point now{*x, *y};
    // What the game put there since the last write is the new resting place
    // (Scaleform keeps positions in twips, a twentieth of a unit).
    constexpr double kTwip = 0.05;
    if (!g.written || std::fabs(now.x - g.written->x) > 2 * kTwip || std::fabs(now.y - g.written->y) > 2 * kTwip) {
        if (!g.resting) log::Line("reticle: the crosshair clip rests at (%.2f, %.2f) in its parent", now.x, now.y);
        g.resting = now;
    }
    if (!aim) {
        if (g.written && SetNumber(movie, g.pathX, g.resting->x) && SetNumber(movie, g.pathY, g.resting->y)) g.written.reset();
        return;
    }
    Placing chain;
    if (const std::string broken = Chain(movie, chain); !broken.empty()) {
        StandDown(movie, broken);
        return;
    }
    const Point centre{chain.x + chain.sx * g.resting->x, chain.y + chain.sy * g.resting->y};
    if (!g.logged) {
        g.logged = true;
        log::Line("reticle: the crosshair rests at (%.2f, %.2f) on the HUD movie's stage, taken as the frame's centre", centre.x,
                  centre.y);
    }
    if (!(centre.x > 0) || !(centre.y > 0)) {
        StandDown(movie, "the crosshair does not rest inside a stage laid from the frame's top-left corner");
        return;
    }
    double width = 0, height = 0;
    if (const std::string why = Unsettled(centre, width, height); !why.empty()) {
        StandDown(movie, why);
        return;
    }
    const rendering::HudPoint stage = OnStage(*aim, centre.x, centre.y, width, height);
    const Point to{(stage.x - chain.x) / chain.sx, (stage.y - chain.y) / chain.sy};
    const bool tookX = SetNumber(movie, g.pathX, to.x);
    if (tookX) g.written = Point{to.x, g.resting->y};
    if (!tookX || !SetNumber(movie, g.pathY, to.y)) {
        StandDown(movie, "the HUD movie did not take " + g.pathX + " and " + g.pathY);
        return;
    }
    g.written = to;
}

// While stood down: the clip's numbers are read, its parents' placing worked out,
// the stage's shape checked against the picture's and the window's, and its own
// place written back unchanged, and the hold lets go once all of it works.
void Recheck(void* movie) {
    const std::optional<double> x = GetNumber(movie, g.pathX), y = GetNumber(movie, g.pathY);
    if (!x || !y) return;
    Placing chain;
    if (!Chain(movie, chain).empty()) return;
    const Point centre{chain.x + chain.sx * *x, chain.y + chain.sy * *y};
    if (!(centre.x > 0) || !(centre.y > 0)) return;
    double width = 0, height = 0;
    if (!Unsettled(centre, width, height).empty()) return;
    if (!SetNumber(movie, g.pathX, *x) || !SetNumber(movie, g.pathY, *y)) return;
    g.failed = false;
    hold::Ready("crosshair");
}

std::uint32_t __stdcall ReaderDetour(void* movie) {
    const std::uint32_t result = g_reader(movie);
    if (!movie) return result;
    for (std::size_t i = 0; i < g.watchedPaths.size(); ++i) g.reading[i] = GetNumber(movie, g.watchedPaths[i]);
    {
        // Swapped, so neither buffer is allocated again.
        std::lock_guard<std::mutex> hold(g.lock);
        g.watched.swap(g.reading);
    }
    if (g.clip && !g.failed) Place(movie);
    else if (g.clip) Recheck(movie);
    return result;
}

// The one reader of `global` in the game modules, by its code around the
// global's name.
std::uintptr_t FindReader(const std::vector<Module>& modules, const std::string& global) {
    std::uintptr_t found = 0;
    for (const Module& m : modules) {
        for (const std::uintptr_t text : FindBytes(m, std::string(1, '\0') + global + std::string(1, '\0'))) {
            const std::uintptr_t name = text + 1;
            std::string head(reinterpret_cast<const char*>(kReaderHead), sizeof kReaderHead);
            head.append(reinterpret_cast<const char*>(&name), sizeof name);
            for (const std::uintptr_t at : FindBytes(m, head)) {
                if (!m.InReadOnly(at)) continue;
                const auto before = Read<std::uint8_t>(at - 1);
                if (!before || *before != 0xCC) continue;
                std::uint8_t body[kReaderReach]{};
                if (!Read(at, body, sizeof body)) continue;
                bool returnsOne = false;
                for (std::size_t i = sizeof kReaderHead + 4; i + 3 <= sizeof body && !returnsOne; ++i)
                    returnsOne = body[i] == 0xC2 && body[i + 1] == 0x04 && body[i + 2] == 0x00;
                if (!returnsOne) continue;
                if (found && found != at)
                    throw std::runtime_error("two functions in the game code read " + global + " off a movie");
                found = at;
            }
        }
    }
    if (!found) throw std::runtime_error("no function in the game code reads " + global + " off a movie the way F.E.A.R. 2's does");
    return found;
}

}  // namespace

void Install(const std::vector<Module>& gameModules, const std::string& movieGlobal, const std::optional<std::string>& clip,
             const std::vector<std::string>& watched) {
    g.watchedPaths = watched;
    g.watched.assign(watched.size(), std::nullopt);
    g.reading.assign(watched.size(), std::nullopt);
    if (clip) {
        g.clip = true;
        g.pathX = *clip + "._x";
        g.pathY = *clip + "._y";
        // _root.HUD.HUDContainer.retHolder: _root.HUD.HUDContainer, _root.HUD, _root.
        for (std::size_t dot = clip->rfind('.'); dot != std::string::npos && dot > 0; dot = clip->rfind('.', dot - 1)) {
            const std::string parent = clip->substr(0, dot);
            g.parents.push_back({parent, parent + "._x", parent + "._y", parent + "._xscale", parent + "._yscale", parent + "._rotation"});
        }
    }
    void* const target = reinterpret_cast<void*>(FindReader(gameModules, movieGlobal));
    cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&ReaderDetour), reinterpret_cast<void**>(&g_reader), ("the reader of " + movieGlobal).c_str());
    log::Line("flash: detoured the game's reader of %s off its HUD movie at 0x%p", movieGlobal.c_str(), target);
    if (clip) log::Line("reticle: the crosshair is the HUD movie's %s", clip->c_str());
    for (const std::string& path : watched) log::Line("flash: the gates read %s off the HUD movie each frame", path.c_str());
}

std::optional<double> Value(const std::string& path) {
    std::lock_guard<std::mutex> hold(g.lock);
    for (std::size_t i = 0; i < g.watchedPaths.size(); ++i)
        if (g.watchedPaths[i] == path) return g.watched[i];
    return std::nullopt;
}

void Aim(const ScreenPoint& at) {
    std::lock_guard<std::mutex> hold(g.lock);
    g.aim = at;
    g.aimAt = std::chrono::steady_clock::now();
}

void Release() {
    std::lock_guard<std::mutex> hold(g.lock);
    g.aim.reset();
}

void NotePicture(double shape) { g_picture.store(shape, std::memory_order_relaxed); }

}  // namespace uht::lithtech::flash
