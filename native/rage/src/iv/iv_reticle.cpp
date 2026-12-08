// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_reticle.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <optional>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game_screen.h"
#include "iv_game.h"
#include "iv_hud_place.h"
#include "iv_view.h"
#include "screen_aim.h"

namespace uht::rage::iv::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace aim = ::uht::rage::reticle;

// bool __thiscall(?, float* x, float* y), reached as __fastcall; the getter
// finds the camera director itself and leaves `this` alone.
using Point = bool(__fastcall*)(void* self, void* edx, float* x, float* y);

struct State {
    Place place;
    LayoutPlace layoutPlace;
    void(__fastcall* layout)(void* self, void* edx) = nullptr;
    double distanceM = 0;
    std::uint32_t lineFlags = 0;
    Point original = nullptr;
    std::atomic<bool> told{false};
    std::atomic<unsigned> refused{0};
};
State* g = nullptr;

enum Refusal : unsigned { kBehind = 1, kNotFinite = 2 };

// Each reason is logged the first time only.
void Refuse(Refusal why, const char* line) {
    if (!(g->refused.fetch_or(why) & why)) log::Line("reticle: %s; the crosshair stays where the game put it", line);
}

// How far along `dir` from `eye` the clean aim meets the world, in metres, or
// the trace's full length when it meets nothing.
double AimDistance(const double eye[3], const double dir[3], bool& hit) {
    const float start[3] = {static_cast<float>(eye[0]), static_cast<float>(eye[1]), static_cast<float>(eye[2])};
    const float end[3] = {static_cast<float>(eye[0] + dir[0] * g->distanceM),
                          static_cast<float>(eye[1] + dir[1] * g->distanceM),
                          static_cast<float>(eye[2] + dir[2] * g->distanceM)};
    // The line test takes no player to ignore as nothing to ignore (GTA IV,
    // RVA 0x653706).
    float at[3];
    const bool laid = g->layout != nullptr;
    hit = line_test::Hit(laid ? g->layoutPlace.lineTest : g->place.lineTest, start, end,
                         PlayerPed(laid ? g->layoutPlace.playerPed : g->place.playerPed), g->lineFlags, at);
    if (!hit) return g->distanceM;
    const double v[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    // The contact measured along the aim, not straight from the eye.
    return aim::Dot(v, dir);
}

// Where the clean aim through `x`, `y` (0 to 1 of the screen from the top left)
// is seen in the drawn view, written over them; left alone when the view is not
// posed or the aim cannot be placed. While the screen's shape leaves the crosshair
// no known place (iv_hud_place.h), the head pose is held for as long as the game
// keeps placing a crosshair, posed or not, and let go once it stops (a brief hold:
// a crosshair that is not drawn needs no place). The hold does not hold first
// person, so the crosshair is still placed then: with the head held the drawn view
// differs from the clean one by the eye's offset alone, and placing it as fractions
// of the screen never leaves it farther from the shot than not placing it, under
// any centred scaling.
void Move(float* x, float* y) {
    const std::optional<Frame> frame = view::LastFrame();
    if (!frame || !Fresh(*frame, GetTickCount64())) return;
    double screenW = 0, screenH = 0;
    if (!::uht::screen::GameWindowSize(screenW, screenH)) screenW = screenH = 0;
    if (const std::string why = hud::FractionsUnsettled(frame->tanX, frame->tanY, screenW, screenH); !why.empty())
        ::uht::hold::HoldBriefly("crosshair", why);
    if (!Posed(*frame)) return;
    const aim::Lens clean{frame->clean, frame->tanX, frame->tanY};
    const aim::Lens drawn{frame->drawn, frame->tanX, frame->tanY};
    const aim::ScreenPoint p{*x, *y};
    double dir[3];
    aim::Through(clean, p, dir);
    const double eye[3] = {frame->clean[12], frame->clean[13], frame->clean[14]};
    bool hit = false;
    const double distanceM = AimDistance(eye, dir, hit);
    if (!(distanceM > 0.0) || !std::isfinite(distanceM)) {
        Refuse(kNotFinite, "the clean aim's trace came back behind the eye or not a number");
        return;
    }
    const std::optional<aim::ScreenPoint> moved = hud::Place(clean, drawn, p, distanceM);
    if (!moved) {
        Refuse(kBehind, "the clean aim lies outside the drawn view");
        return;
    }
    if (!g->told.exchange(true))
        log::Line("reticle: the crosshair moved from %.3f, %.3f to %.3f, %.3f, where the clean aim lands %.2f m out (%s)", p.x,
                  p.y, moved->x, moved->y, distanceM, hit ? "the trace hit" : "the trace hit nothing");
#ifdef UHT_DEV_INPUT
    static std::uint64_t lastSample = 0;
    if (const std::uint64_t now = GetTickCount64(); now - lastSample >= 1000) {
        lastSample = now;
        log::Line("reticle: dev sample: %.3f, %.3f to %.3f, %.3f, %.2f m (%s), eye moved %.3f m", p.x, p.y, moved->x,
                  moved->y, distanceM, hit ? "hit" : "no hit",
                  std::sqrt(std::pow(frame->drawn[12] - frame->clean[12], 2.0f) +
                            std::pow(frame->drawn[13] - frame->clean[13], 2.0f) +
                            std::pow(frame->drawn[14] - frame->clean[14], 2.0f)));
    }
#endif
    *x = static_cast<float>(moved->x);
    *y = static_cast<float>(moved->y);
}

bool __fastcall Detour(void* self, void* edx, float* x, float* y) {
    const bool shown = g->original(self, edx, x, y);
    if (shown) Move(x, y);
    return shown;
}

// The layout can return before its setters, leaving the place this detour
// wrote; the game's own place goes back first so a moved point is never moved
// again. One record per crosshair element, the longest unused one given to a
// new element (a HUD rebuilt on a load makes new ones). Game thread only.
struct Placed {
    const void* element = nullptr;
    float gameX = 0, gameY = 0, x = 0, y = 0;
    std::uint64_t used = 0;
};
Placed g_placed[4];
std::uint64_t g_layouts = 0;

void __fastcall LayoutDetour(void* self, void* edx) {
    if (*static_cast<const std::uintptr_t*>(self) != g->layoutPlace.vtable) {
        g->layout(self, edx);
        return;
    }
    auto* e = static_cast<std::uint8_t*>(self);
    auto* x = reinterpret_cast<float*>(e + g->layoutPlace.across);
    auto* y = reinterpret_cast<float*>(e + g->layoutPlace.down);
    Placed* r = &g_placed[0];
    for (Placed& p : g_placed) {
        if (p.element == self) {
            r = &p;
            break;
        }
        if (p.used < r->used) r = &p;
    }
    if (r->element == self && *x == r->x && *y == r->y) {
        *x = r->gameX;
        *y = r->gameY;
    }
    g->layout(self, edx);
    *r = {self, *x, *y, 0, 0, ++g_layouts};
    Move(x, y);
    r->x = *x;
    r->y = *y;
}

}  // namespace

void Install(const Place& place, double distanceM, std::uint32_t lineFlags) {
    g = new State();
    g->place = place;
    g->distanceM = distanceM;
    g->lineFlags = lineFlags;
    cameraunlock::hooks::InstallHookOrThrow(place.point, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original),
                                            "the HUD's reticle point getter");
}

void InstallLayout(const LayoutPlace& place, double distanceM, std::uint32_t lineFlags) {
    g = new State();
    g->layoutPlace = place;
    g->distanceM = distanceM;
    g->lineFlags = lineFlags;
    cameraunlock::hooks::InstallHookOrThrow(place.layout, reinterpret_cast<void*>(&LayoutDetour), reinterpret_cast<void**>(&g->layout), "the UI layout");
}

}  // namespace uht::rage::iv::reticle
