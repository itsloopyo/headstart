// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <optional>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "iw_math.h"
#include "trace.h"
#include "view.h"

namespace uht::iw::reticle {
namespace {

namespace log = ::cameraunlock::logging;

#ifdef UHT_DEV_INPUT
constexpr unsigned long long kLogMs = 1000;
#else
constexpr unsigned long long kLogMs = 60000;
#endif
// The HUD is drawn on a virtual screen this many units high.
[[maybe_unused]] constexpr double kHudHeight = 480.0;
// How near a unit length a vector handed to the HUD's projection is a direction.
constexpr double kUnitTolerance = 1e-3;
// How far out a direction is placed: far enough that a lean moves it nowhere.
constexpr double kDirectionReach = 1e6;

struct State {
    found::Crosshair crosshair;
    found::Trace trace;
    unsigned long long loggedAt = 0;
};

State* g = nullptr;

// `x` and `y` hold where the game put the crosshair on the clean view: the
// offset from the centre of the 640 by 480 screen the HUD is drawn on, which
// the game works out as scale * (aim . axis) / (tan * (aim . forward)).
void __cdecl Place(float* x, float* y) {
    const std::optional<view::Clean> clean = view::ReadClean();
    if (!clean) return;
    const std::optional<View> drawn = view::Drawn(clean->view);
    if (!drawn) return;
    const View& v = clean->view;
    const auto& c = g->crosshair;
    V3 aim = Add(v.forward, Add(Scale(v.left, *x * clean->tanX / c.scaleX), Scale(v.up, *y * clean->tanY / c.scaleY)));
    aim = Scale(aim, 1.0 / Length(aim));
    const double reach = uht::view::kAimCastCm / kCmPerUnit;
    const trace::Hit hit = trace::Line(g->trace, v.origin, Add(v.origin, Scale(aim, reach)));
    const V3 point = Add(v.origin, Scale(aim, reach * hit.fraction));
    const std::optional<ScreenOffset> at = Project(*drawn, point, clean->tanX, clean->tanY);
    if (!at) return;
    const float cleanX = *x, cleanY = *y;
    *x = static_cast<float>(-2 * c.scaleX * at->x);
    *y = static_cast<float>(-2 * c.scaleY * at->y);
    const unsigned long long now = GetTickCount64();
    if (now - g->loggedAt >= kLogMs) {
        g->loggedAt = now;
        log::Line("reticle: the shot lands %.0f units out; the crosshair goes from %.1f, %.1f to %.1f, %.1f of the 640 by 480 HUD",
                  reach * hit.fraction, cleanX, cleanY, *x, *y);
    }
}

#ifdef _WIN64
// The game's placement takes the client game, then where x and y go; the
// fourth argument register is handed on as it came.
using CalcFn = std::uintptr_t (*)(std::uintptr_t cg, float* x, float* y, std::uintptr_t d);
CalcFn g_calc = nullptr;

std::uintptr_t Calc(std::uintptr_t cg, float* x, float* y, std::uintptr_t d) {
    const std::uintptr_t r = g_calc(cg, x, y, d);
    Place(x, y);
    return r;
}
#else
// Read by the detour's assembly, so plain globals.
void* g_calc = nullptr;
void(__cdecl* g_place)(float* x, float* y) = nullptr;

// The game's placement takes the client game in edx and writes x to [edi] and
// y to [esi], with no stack arguments: the original runs with every register
// as the game called it, Place gets the two pointers from the copies pushed
// before it, and the caller gets every register back as the original left it.
__declspec(naked) void Calc() {
    __asm {
        push esi
        push edi
        call dword ptr [g_calc]
        pushad
        // Past pushad's 32 bytes: the copy of edi, then of esi.
        push dword ptr [esp + 36]
        push dword ptr [esp + 36]
        call dword ptr [g_place]
        add esp, 8
        popad
        lea esp, [esp + 8]
        ret
    }
}
#endif

// The crosshair's draw puts it at the centre unless cg_crosshairDynamic is on.
// With the head's view drawn the centre is not where the shot goes, so for the
// draw alone the setting reads on whenever the pose is applied, and the
// crosshair goes where Place put it: the game's own dynamic crosshair, which
// also shows the weapon's kick and sway, moved onto the head's view.
// Returns cg_crosshairDynamic's value when it was set on here, to set back
// off after the draw, or null.
std::uint8_t* ForceDynamic() {
    const auto dvar = *reinterpret_cast<const std::uintptr_t*>(g->crosshair.dynamic.global);
    auto* on = dvar ? reinterpret_cast<std::uint8_t*>(dvar + g->crosshair.dynamic.current) : nullptr;
    const std::optional<view::Clean> clean = view::ReadClean();
    if (!on || *on || !clean || !view::Drawn(clean->view)) return nullptr;
    *on = 1;
    return on;
}

#ifdef _WIN64
// The local client's number in ecx; the other argument registers handed on.
using DrawFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
DrawFn g_draw = nullptr;

std::uintptr_t Draw(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    std::uint8_t* forced = ForceDynamic();
    const std::uintptr_t r = g_draw(a, b, c, d);
    if (forced) *forced = 0;
    return r;
}
#else
using DrawFn = void(__cdecl*)(void* playerState);
DrawFn g_draw = nullptr;

void __cdecl Draw(void* playerState) {
    std::uint8_t* forced = ForceDynamic();
    g_draw(playerState);
    if (forced) *forced = 0;
}
#endif

#ifndef _WIN64
// The name of the character under the crosshair is drawn a fixed distance
// below the screen's centre, which is where the crosshair is on the clean
// view. While the HUD is placed for the drawn view it goes with the clean
// view's centre: shifted by where Place puts a crosshair the game put at the
// centre.
// Read by the detours' assembly, so plain globals. g_inPopup is 1 inside the
// popup's draw until its first text, which works the shift out (most frames
// show no name and draw none), and 2 after.
void* g_popupDraw = nullptr;
void* g_popupText = nullptr;
std::uint8_t g_inPopup = 0;
float g_popupShift[2] = {};

void __cdecl ShiftText(float* x, float* y) {
    if (g_inPopup == 1) {
        g_inPopup = 2;
        float cx = 0, cy = 0;
        Place(&cx, &cy);
        g_popupShift[0] = cx;
        g_popupShift[1] = cy;
    }
    *x += g_popupShift[0];
    *y += g_popupShift[1];
}

void(__cdecl* g_shiftText)(float*, float*) = &ShiftText;

// The local client's number comes in eax, and no stack arguments.
__declspec(naked) void PopupDraw() {
    __asm {
        mov byte ptr [g_inPopup], 1
        call dword ptr [g_popupDraw]
        mov byte ptr [g_inPopup], 0
        ret
    }
}

// The alignments come in eax and ecx; x and y are the fourth and fifth
// stack arguments. Only the popup's own calls are shifted.
__declspec(naked) void PopupText() {
    __asm {
        cmp byte ptr [g_inPopup], 0
        je pass
        pushad
        // y, then x: past pushad's 32 bytes and the return address.
        lea eax, [esp + 32 + 0x14]
        push eax
        lea eax, [esp + 4 + 32 + 0x10]
        push eax
        call dword ptr [g_shiftText]
        add esp, 8
        popad
    pass:
        jmp dword ptr [g_popupText]
    }
}
#endif

found::HudProjection g_hud;
unsigned long long g_hudLoggedAt = 0;

// A point the HUD pins to the world (`point`, less the clean origin) moved
// from where the clean view puts it (`out`, in units `across` wide and `high`
// tall) to where the drawn view does. False when it is in front of the game's
// eye but behind the head's; nothing when it is left where the game put it.
// With `directions`, a unit-length `point` is a direction with no distance,
// placed at its far end: by the turn alone. In iw4sp.exe (Steam, linked
// 2026-09-16) one of the projection's two callers, at +0x96780, normalises
// what it hands on; the other, +0x966E0, hands on the point less the origin.
std::optional<bool> MoveHud(const float* point, float* out, double across, double high, bool directions) {
    const std::optional<view::Clean> clean = view::ReadClean();
    if (!clean) return std::nullopt;
    const std::optional<View> drawn = view::Drawn(clean->view);
    if (!drawn) return std::nullopt;
    V3 d{point[0], point[1], point[2]};
    if (directions && std::fabs(Length(d) - 1.0) < kUnitTolerance) d = Scale(d, kDirectionReach);
    const V3 world = Add(clean->view.origin, d);
    const std::optional<ScreenOffset> was = Project(clean->view, world, clean->tanX, clean->tanY);
    if (!was) return std::nullopt;
    const std::optional<ScreenOffset> now = Project(*drawn, world, clean->tanX, clean->tanY);
    if (!now) return false;
    const float x = out[0], y = out[1];
    out[0] = static_cast<float>(x + (now->x - was->x) * across);
    out[1] = static_cast<float>(y + (now->y - was->y) * high);
    const unsigned long long t = GetTickCount64();
    if (t - g_hudLoggedAt >= kLogMs) {
        g_hudLoggedAt = t;
        log::Line("reticle: a point the HUD pins to the world goes from %.1f, %.1f to %.1f, %.1f", x, y, out[0], out[1]);
    }
    return true;
}

#ifdef _WIN64
// The local client, the screen placement, the point less the clean origin
// and where x and y go, in the placement's real pixels; al whether the point
// is in front.
using ProjectFn = std::uintptr_t (*)(std::uintptr_t client, const std::uint8_t* placement, const float* point, float* out);
ProjectFn g_project = nullptr;

// A point behind the head's eye is reported as not in front, as the game's
// own projection reports a point behind its eye.
std::uintptr_t HudProject(std::uintptr_t client, const std::uint8_t* placement, const float* point, float* out) {
    const std::uintptr_t r = g_project(client, placement, point, out);
    if (!(r & 0xFF)) return r;
    const float* size = reinterpret_cast<const float*>(placement + g_hud.size);
    return MoveHud(point, out, size[0], size[1], true) == false ? r & ~std::uintptr_t{0xFF} : r;
}
#else
// The HUD projection: one stack argument, the point less the clean origin;
// x and y to [edi] and [edi+4]; al whether the point is in front.
void* g_project = nullptr;
std::uint32_t(__cdecl* g_placeHud)(const float* point, float* out, std::uint32_t eax) = nullptr;

// Returns the eax the game's caller gets: al cleared for a point that is in
// front of the game's eye but behind the head's. The caller that tests al
// then draws nothing; the callers that do not keep the game's own place.
std::uint32_t __cdecl PlaceHud(const float* point, float* out, std::uint32_t eax) {
    if (!(eax & 0xFF)) return eax;
    // Across, the HUD's width is the aspect global times its height.
    const double across = *reinterpret_cast<const float*>(g_hud.aspect) * kHudHeight;
    return MoveHud(point, out, across, kHudHeight, false) == false ? eax & ~0xFFu : eax;
}

__declspec(naked) void HudProject() {
    __asm {
        push dword ptr [esp + 4]
        call dword ptr [g_project]
        add esp, 4
        pushad
        push eax
        push edi
        // The point: the caller's argument, past pushad's 32 bytes, the two pushes and the return address.
        push dword ptr [esp + 32 + 8 + 4]
        call dword ptr [g_placeHud]
        add esp, 12
        // Into the eax that popad restores, the highest of its eight slots.
        mov [esp + 28], eax
        popad
        ret
    }
}
#endif

}  // namespace

void InstallHud(const found::HudProjection& hud) {
    g_hud = hud;
#ifdef _WIN64
    cameraunlock::hooks::InstallHookOrThrow(hud.project, reinterpret_cast<void*>(&HudProject), reinterpret_cast<void**>(&g_project), "the HUD's projection of the world");
#else
    g_placeHud = &PlaceHud;
    cameraunlock::hooks::InstallHookOrThrow(hud.project, reinterpret_cast<void*>(&HudProject), &g_project, "the HUD's projection of the world");
#endif
    log::Line("reticle: the HUD's projection of the world (%p) hooked", reinterpret_cast<void*>(hud.project));
}

#ifndef _WIN64
void InstallNamePopup(const found::NamePopup& popup) {
    cameraunlock::hooks::InstallHookOrThrow(popup.text, reinterpret_cast<void*>(&PopupText), &g_popupText, "the text draw the name under the crosshair is drawn with");
    cameraunlock::hooks::InstallHookOrThrow(popup.draw, reinterpret_cast<void*>(&PopupDraw), &g_popupDraw, "the draw of the name under the crosshair");
    log::Line("reticle: the name under the crosshair (%p, its text by %p) goes with the clean view's centre",
              reinterpret_cast<void*>(popup.draw), reinterpret_cast<void*>(popup.text));
}
#endif

void Install(const found::Crosshair& crosshair, const found::Trace& trace) {
    g = new State();
    g->crosshair = crosshair;
    g->trace = trace;
#ifdef _WIN64
    cameraunlock::hooks::InstallHookOrThrow(crosshair.calc, reinterpret_cast<void*>(&Calc), reinterpret_cast<void**>(&g_calc), "the crosshair's placement");
#else
    g_place = &Place;
    cameraunlock::hooks::InstallHookOrThrow(crosshair.calc, reinterpret_cast<void*>(&Calc), &g_calc, "the crosshair's placement");
#endif
    cameraunlock::hooks::InstallHookOrThrow(crosshair.draw, reinterpret_cast<void*>(&Draw), reinterpret_cast<void**>(&g_draw), "the crosshair's draw");
    log::Line("reticle: the crosshair's placement (%p) and draw (%p) hooked", reinterpret_cast<void*>(crosshair.calc),
              reinterpret_cast<void*>(crosshair.draw));
}

}  // namespace uht::iw::reticle
