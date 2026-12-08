// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include "rw_clip2d.h"
#include "rw_profile.h"
#include "rw_types.h"

// A game whose 3D is drawn at a fixed shape, kept so on a wider screen
// ([widescreen]). The scene camera's view window is widened to the screen's
// shape while it draws, at the height the game gave it, so the 3D keeps its
// height and shows more at the sides; the planes the game culls against
// ([widescreen] frustum) are widened with it. Each 2D draw RenderWare's
// device makes on the screen is pulled in to the middle 4:3 of it, the shape
// the game lays its 2D out for, so the HUD, the menus and the movies keep
// their shape between black sides. A full-width draw that is untextured (a
// fade) or a small texture laid over the picture (film grain) keeps the whole
// width, and so does what is placed over the 3D rather than laid out on the
// screen (LaidOutOnScreen). Nothing is pulled in while the game's own view
// window is already as wide as the screen. A game drawn from a [camera] frame
// of its own has its camera's window widened as it sets it instead, and its
// 2D left as it draws it ([widescreen] camera).
namespace uht::rw::widescreen {

inline constexpr double kDesigned = 4.0 / 3.0;

// A view window's shape: its width over its height, 0 for one with no size.
inline double WindowAspect(const V2& w) { return w.x > 0 && w.y > 0 ? static_cast<double>(w.x) / w.y : 0; }

// The view window `window` drawn on a screen `aspect` wide: as wide as the
// screen at the window's own height. Unchanged on a screen no wider than the
// window, or than 4:3 (a game may draw a window a little narrower than 4:3 on
// a 4:3 screen, as Manhunt's 1.28 is, and keeps it so there).
inline V2 WidenedWindow(const V2& window, double aspect) {
    const double designed = WindowAspect(window);
    if (!(designed > 0) || !(aspect > designed * 1.001) || !(aspect > kDesigned * 1.001)) return window;
    return {static_cast<float>(window.y * aspect), window.y};
}

// How far the 2D draws are pulled in on a screen `aspect` wide, so what the
// game laid out for a screen `designed` wide keeps its shape: 1 on a screen
// no wider.
inline double HudScaleForAspect(double aspect, double designed) { return aspect > designed * 1.001 ? designed / aspect : 1.0; }

// The same for a screen `width` by `height`.
inline double HudScaleFor(int width, int height, double designed = kDesigned) {
    return width > 0 && height > 0 ? HudScaleForAspect(static_cast<double>(width) / height, designed) : 1.0;
}

// A 2D draw's x on a screen `width` across, pulled in about its middle.
inline float Squeezed(float x, int width, double scale) { return static_cast<float>(width / 2.0 + (x - width / 2.0) * scale); }

// Whether a 2D draw is laid out on the screen (the HUD, the menus, a movie)
// and so pulled in with it, rather than placed over the 3D where the widened
// view puts it. The GTAs' CSprite2d, which draws their HUD, menus and text,
// puts its corners at the device's near screen depth (RwIm2DGetNearScreenZ:
// GTA III 0x51F3F7, Vice City 0x578850, San Andreas 0x756AC7 on the Steam
// builds), while a sprite placed in
// the world (a corona, a particle, a lock-on mark) is drawn at its own depth
// behind it, at the place the widened view gives it. A copy of the screen (a
// camera texture: San Andreas's colour filter and heat haze, the trails) is
// laid back over the picture where it was taken. Inside the profile's hud
// function every draw is the HUD's.
inline bool LaidOutOnScreen(float z, float nearScreenZ, bool inHud, bool screenCopy) {
    if (screenCopy) return false;
    return inHud || z == nearScreenZ;
}

// The two black bars over the screen past its middle band, as a triangle list
// of 12 vertices at depth `z`: left of the band and right of it, each the full
// height. None on a screen whose 2D is not pulled in.
inline constexpr int kSideBarVertices = 12;
inline int SideBars(int width, int height, double scale, float z, clip2d::Vertex out[kSideBarVertices]) {
    if (!(width > 0 && height > 0 && scale < 1.0)) return 0;
    const float lo = Squeezed(0.0f, width, scale), hi = Squeezed(static_cast<float>(width), width, scale);
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const float bars[2][2] = {{0.0f, lo}, {hi, w}};
    int n = 0;
    for (const auto& b : bars) {
        const clip2d::Vertex tl{b[0], 0, z, 1, 0xFF000000u, 0, 0}, tr{b[1], 0, z, 1, 0xFF000000u, 0, 0};
        const clip2d::Vertex bl{b[0], h, z, 1, 0xFF000000u, 0, 0}, br{b[1], h, z, 1, 0xFF000000u, 0, 0};
        for (const clip2d::Vertex& v : {tl, tr, br, tl, br, bl}) out[n++] = v;
    }
    return n;
}

// A fraction of the screen's width the game's HUD places something at, and
// where on the screen it is drawn once pulled in; and back.
inline double ShownFraction(double placed, double scale) { return 0.5 + (placed - 0.5) * scale; }
inline double PlacedFraction(double shown, double scale) { return 0.5 + (shown - 0.5) / scale; }

// A culling plane's normal in camera space (x across the screen, y ahead, z
// up; a point is culled when its distance along the normal passes the
// sphere's radius) for a view widened `k` times across: the normal of the
// plane through the eye that sits where the widened view puts the old one, at
// the old normal's length. A plane with no part across the screen (top,
// bottom) is unchanged.
inline void WidenedNormal(const float in[3], double k, float out[3]) {
    const double x = in[0] / k, y = in[1], z = in[2];
    const double was = std::sqrt(static_cast<double>(in[0]) * in[0] + static_cast<double>(in[1]) * in[1] + static_cast<double>(in[2]) * in[2]);
    const double now = std::sqrt(x * x + y * y + z * z);
    const double scale = now > 0 ? was / now : 0;
    out[0] = static_cast<float>(x * scale);
    out[1] = static_cast<float>(y * scale);
    out[2] = static_cast<float>(z * scale);
}

// The number of planes in a [widescreen] frustum, each a normal of three
// floats, [widescreen] frustum_stride bytes from the last.
inline constexpr int kFrustumPlanes = 4;

// Widens the `stride` bytes apart normals at `planes` `k` times across.
inline void WidenNormals(float* planes, int stride, double k) {
    for (int i = 0; i < kFrustumPlanes; ++i) {
        float* n = planes + i * (stride / static_cast<int>(sizeof(float)));
        const float in[3] = {n[0], n[1], n[2]};
        WidenedNormal(in, k, n);
    }
}

// Puts the 2D draws through the backend once RenderWare has opened its
// device; with [widescreen] camera, hooks RwCameraSetViewWindow instead, to
// widen that camera's window as the game sets it. With frustum_after, hooks
// it to widen the frustum each time the game works it out. The profile's
// functions and values must have been found. `on` is the Widescreen setting
// at start; an edit to it applies from the next frame, and while it is off the
// game draws its picture and its 2D as it would without the backend.
void Start(const profile::Widescreen& w, bool on);

// Widens the camera's view window for the screen it draws on, or puts back a
// widening the game has since overwritten; the frustum is widened with it.
// True when the window changed. Render thread.
bool Widen(std::uintptr_t camera);

// Draws the screen black past its middle band while any of [widescreen]
// black_sides_while reads true and `camera` is widened: a scope's view or the
// pause menu keeps the picture the game draws on its own 4:3 screen. Called as the camera's
// drawing ends, after its HUD. Render thread.
void CoverSides(std::uintptr_t camera);

// Puts the camera's view window back when it still holds the widening; true
// when the window changed. The frustum keeps the widening: the game works it
// out afresh each frame, and its own tests between frames (what is on
// screen) see the screen as it is drawn. Render thread.
bool Narrow(std::uintptr_t camera);

// The view window the game gave `camera`, which holds `now`: the one it held
// before it was widened, or `now` when it is not widened. Render thread.
V2 GameWindow(std::uintptr_t camera, const V2& now);

// The half-width of the view window the game gave the camera last widened,
// when the camera's window holds `now` across: the one before the widening,
// or `now` when it is not widened. For a game whose view window is read by
// value ([camera] view_window). Render thread.
float GameHalfWidth(float now);

// How much the 2D draws are pulled in across the screen now: 1 on a 4:3 or
// narrower screen, while the game's own view window is as wide as the screen,
// or without [widescreen].
double HudScale();

}  // namespace uht::rw::widescreen
