// SPDX-License-Identifier: LicenseRef-Headstart AND Zlib
// Copyright (c) 2026 itsloopyo

#include "rw_widescreen.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "config.h"
#include "feature_log.h"
#include "memory.h"
#include "rw_clip2d.h"
#include "rw_hook.h"
#include "rw_live.h"
#include "rw_types.h"

namespace uht::rw::widescreen {
namespace {

namespace log = cameraunlock::logging;

using Im2DVertex = clip2d::Vertex;

// The device's render state getter and 2D draws, shaped as plugin-sdk's
// shared/RenderWare.h declares them (zlib licence).
using RenderStateSetFn = int(__cdecl*)(int state, void* value);
using RenderStateGetFn = int(__cdecl*)(int state, void* value);
using LineFn = int(__cdecl*)(Im2DVertex* vertices, int count, int a, int b);
using TriangleFn = int(__cdecl*)(Im2DVertex* vertices, int count, int a, int b, int c);
using PrimitiveFn = int(__cdecl*)(int type, Im2DVertex* vertices, int count);
using IndexedFn = int(__cdecl*)(int type, Im2DVertex* vertices, int count, void* indices, int indexCount);
// RwRenderState: the bound texture's raster, the depth test and write, vertex
// alpha, fog and the cull mode, and rwCULLMODECULLNONE.
constexpr int kTextureRasterState = 1;
constexpr int kZTestState = 6, kZWriteState = 8, kVertexAlphaState = 12, kFogState = 14, kCullModeState = 20;
constexpr std::uintptr_t kCullNone = 1;
constexpr std::int32_t kPatternSize = 128;

struct State {
    std::uintptr_t engine = 0;
    std::string device;
    using SetViewWindowFn = void*(__cdecl*)(void* camera, const V2* window);
    SetViewWindowFn setViewWindow = nullptr;
    // The RwDevice the 2D draws were taken from, set once its functions above are.
    std::atomic<std::uintptr_t> deviceAt{0};
    RenderStateSetFn stateSet = nullptr;
    RenderStateGetFn stateGet = nullptr;
    LineFn line = nullptr;
    TriangleFn triangle = nullptr;
    PrimitiveFn primitive = nullptr;
    IndexedFn indexed = nullptr;
    std::vector<Im2DVertex> squeezed, cut;
    // Below 0 until the first Widen: the 2D is pulled in by the screen's shape alone until then.
    std::atomic<double> hudScale{-1.0};
    // The Widescreen setting as last read, set on the config watcher's thread.
    std::atomic<bool> on{true};
    // How deep the render thread is in the profile's hud functions.
    int inHud = 0;
    std::vector<profile::Path> blackSidesWhile;
    const profile::Path* toldBlackSidesFor = nullptr;
    bool toldBlackSidesUnread = false;
    // Whether the last screen drawn was widened, for a line each time that changes: 0 not yet told.
    int toldWidened = 0;
    // The camera last widened, its window before and after.
    std::uintptr_t widened = 0;
    // The camera path: whether a window has been set since the start, and the setting as the draw thread last applied it.
    bool sawWindow = false;
    bool cameraOn = true;
    V2 before{}, ours{};
    // The planes the game culls against, what their normals held once widened, and how many times across the
    // frustum is widened after the game works it out ([widescreen] frustum_after): the last widening's.
    float* frustum = nullptr;
    int frustumStride = 12;
    bool frustumWidened = false;
    float frustumOurs[kFrustumPlanes * 3]{};
    std::atomic<double> frustumK{1.0};
    // [widescreen] camera: the value holding the camera widened as the game sets its window, and the screen's size.
    std::string camera, screenWidth, screenHeight;
    bool toldNoScreen = false;
};
State* g = nullptr;

std::uint8_t RasterType(std::uintptr_t raster) { return *reinterpret_cast<const std::uint8_t*>(raster + raster::kType) & kRasterTypeMask; }

// Manhunt's HUD draw takes the camera and a flag (0x5EF962), the GTAs' takes nothing: the caller clears a cdecl's
// arguments, so two passed on do for both.
using HudFn = void(__cdecl*)(std::uint32_t, std::uint32_t);
HudFn g_hudOriginal = nullptr, g_hudTextOriginal = nullptr;
using FrustumFn = void(__thiscall*)(void* self);
FrustumFn g_frustumOriginal = nullptr;

void __cdecl HudDetour(std::uint32_t a, std::uint32_t b) {
    ++g->inHud;
    g_hudOriginal(a, b);
    --g->inHud;
}

void __cdecl HudTextDetour(std::uint32_t a, std::uint32_t b) {
    ++g->inHud;
    g_hudTextOriginal(a, b);
    --g->inHud;
}

// The aspect of what `camera` draws on, or 0 when it draws into a texture.
double ScreenAspect(std::uintptr_t camera) {
    const std::uint32_t raster = mem::U32(camera + camera::kFrameBuffer);
    if (!raster || RasterType(raster) != kRasterTypeCamera) return 0;
    const auto w = *reinterpret_cast<const std::int32_t*>(raster + raster::kWidth);
    const auto h = *reinterpret_cast<const std::int32_t*>(raster + raster::kHeight);
    return w > 0 && h > 0 ? static_cast<double>(w) / h : 0;
}

// How a 2D draw goes: as the game made it, pulled in to the middle 4:3, or
// pulled in and cut to it where it reaches past (a HUD part the game slides
// in from beyond the edge of its 4:3 screen).
enum class Draw { AsIs, Pulled, Cut };

// Pulls the draw's vertices in to g->squeezed; the band they must keep to
// goes in lo and hi.
Draw Pull(const Im2DVertex* v, int count, float& lo, float& hi) {
    if (!v || count <= 0 || !g->on.load(std::memory_order_relaxed) || g->hudScale.load(std::memory_order_relaxed) == 1.0) return Draw::AsIs;
    const std::uintptr_t camera = mem::U32(mem::U32(g->engine) + engine::kCurrentCamera);
    if (!camera) return Draw::AsIs;
    const std::uint32_t raster = mem::U32(camera + camera::kFrameBuffer);
    if (!raster || RasterType(raster) != kRasterTypeCamera) return Draw::AsIs;
    const auto w = *reinterpret_cast<const std::int32_t*>(raster + raster::kWidth);
    const auto h = *reinterpret_cast<const std::int32_t*>(raster + raster::kHeight);
    const double scale = HudScaleFor(w, h);
    if (scale == 1.0) return Draw::AsIs;
    std::uintptr_t texture = 0;
    g->stateGet(kTextureRasterState, &texture);
    const float nearZ = *reinterpret_cast<const float*>(g->deviceAt.load(std::memory_order_acquire) + device::kNearScreenZ);
    if (!LaidOutOnScreen(v[0].z, nearZ, g->inHud > 0, texture && RasterType(texture) == kRasterTypeCameraTexture)) return Draw::AsIs;
    // Across the whole screen, a fade (no texture) or a pattern laid over the picture (film grain, scan lines: a
    // texture under 128 pixels each way, seen at 64x64 and 16x2) keeps the whole width; a picture (a movie, a
    // menu's backdrop, a cutscene's frame) is pulled in with the rest.
    float least = v[0].x, most = v[0].x;
    for (int i = 1; i < count; ++i) least = std::min(least, v[i].x), most = std::max(most, v[i].x);
    if (least <= 0.5f && most >= static_cast<float>(w) - 0.5f) {
        if (!texture || (*reinterpret_cast<const std::int32_t*>(texture + raster::kWidth) < kPatternSize &&
                         *reinterpret_cast<const std::int32_t*>(texture + raster::kHeight) < kPatternSize))
            return Draw::AsIs;
    }
    lo = widescreen::Squeezed(0.0f, w, scale);
    hi = widescreen::Squeezed(static_cast<float>(w), w, scale);
    g->squeezed.assign(v, v + count);
    bool inside = true;
    for (Im2DVertex& p : g->squeezed) {
        p.x = widescreen::Squeezed(p.x, w, scale);
        inside = inside && p.x >= lo - 0.5f && p.x <= hi + 0.5f;
    }
    return inside ? Draw::Pulled : Draw::Cut;
}

// The cut draw, as a list of what it was made of.
int DrawCut(int type, const std::uint16_t* indices, int count, float lo, float hi) {
    g->cut.clear();
    int list = type;
    if (type == clip2d::kLineList || type == clip2d::kPolyLine) {
        clip2d::Lines(type, g->squeezed.data(), indices, count, lo, hi, g->cut);
        list = clip2d::kLineList;
    } else if (type == clip2d::kPointList) {
        clip2d::Points(g->squeezed.data(), indices, count, lo, hi, g->cut);
    } else {
        clip2d::Triangles(type, g->squeezed.data(), indices, count, lo, hi, g->cut);
        list = clip2d::kTriList;
    }
    return g->cut.empty() ? 1 : g->primitive(list, g->cut.data(), static_cast<int>(g->cut.size()));
}

int __cdecl Line(Im2DVertex* v, int count, int a, int b) {
    float lo = 0, hi = 0;
    switch (Pull(v, count, lo, hi)) {
        case Draw::AsIs: return g->line(v, count, a, b);
        case Draw::Pulled: return g->line(g->squeezed.data(), count, a, b);
        case Draw::Cut: break;
    }
    const std::uint16_t ends[2] = {static_cast<std::uint16_t>(a), static_cast<std::uint16_t>(b)};
    return DrawCut(clip2d::kLineList, ends, 2, lo, hi);
}

int __cdecl Triangle(Im2DVertex* v, int count, int a, int b, int c) {
    float lo = 0, hi = 0;
    switch (Pull(v, count, lo, hi)) {
        case Draw::AsIs: return g->triangle(v, count, a, b, c);
        case Draw::Pulled: return g->triangle(g->squeezed.data(), count, a, b, c);
        case Draw::Cut: break;
    }
    const std::uint16_t corners[3] = {static_cast<std::uint16_t>(a), static_cast<std::uint16_t>(b), static_cast<std::uint16_t>(c)};
    return DrawCut(clip2d::kTriList, corners, 3, lo, hi);
}

int __cdecl Primitive(int type, Im2DVertex* v, int count) {
    float lo = 0, hi = 0;
    switch (Pull(v, count, lo, hi)) {
        case Draw::AsIs: return g->primitive(type, v, count);
        case Draw::Pulled: return g->primitive(type, g->squeezed.data(), count);
        case Draw::Cut: break;
    }
    return DrawCut(type, nullptr, count, lo, hi);
}

int __cdecl Indexed(int type, Im2DVertex* v, int count, void* indices, int indexCount) {
    float lo = 0, hi = 0;
    switch (Pull(v, count, lo, hi)) {
        case Draw::AsIs: return g->indexed(type, v, count, indices, indexCount);
        case Draw::Pulled: return g->indexed(type, g->squeezed.data(), count, indices, indexCount);
        case Draw::Cut: break;
    }
    return DrawCut(type, static_cast<const std::uint16_t*>(indices), indexCount, lo, hi);
}

void Swap(std::uintptr_t device, std::size_t offset, void* ours) {
    InterlockedExchange(reinterpret_cast<volatile LONG*>(device + offset), static_cast<LONG>(reinterpret_cast<std::uintptr_t>(ours)));
}

// RenderWare fills its device's functions when it opens the engine, which
// may be after the backend starts; ours go in once it has, and again if it
// fills them anew. A round that sees any of ours among them is one caught
// part way through a refill, and waits for the next.
void Watch() {
    const auto started = std::chrono::steady_clock::now();
    bool told = false, toldWaiting = false;
    for (;; std::this_thread::sleep_for(std::chrono::milliseconds(250))) {
        const std::uintptr_t device = live::AddressOf(g->device);
        const std::uint32_t slots[] = {device ? mem::U32(device + device::kRenderStateSet) : 0u,
                                       device ? mem::U32(device + device::kRenderStateGet) : 0u,
                                       device ? mem::U32(device + device::kIm2DLine) : 0u,
                                       device ? mem::U32(device + device::kIm2DTriangle) : 0u,
                                       device ? mem::U32(device + device::kIm2DPrimitive) : 0u,
                                       device ? mem::U32(device + device::kIm2DIndexed) : 0u};
        if (std::find(std::begin(slots), std::end(slots), 0u) != std::end(slots)) {
            if (!told && !toldWaiting && std::chrono::steady_clock::now() - started > std::chrono::seconds(60)) {
                toldWaiting = true;
                log::Line("widescreen: RenderWare's device has no 2D draws after 60 s; the HUD is not pulled in until it has");
            }
            continue;
        }
        const auto isOurs = [](std::uint32_t f) {
            return f == reinterpret_cast<std::uintptr_t>(&Line) || f == reinterpret_cast<std::uintptr_t>(&Triangle) ||
                   f == reinterpret_cast<std::uintptr_t>(&Primitive) || f == reinterpret_cast<std::uintptr_t>(&Indexed);
        };
        if (std::any_of(std::begin(slots), std::end(slots), isOurs)) continue;
        g->stateSet = reinterpret_cast<RenderStateSetFn>(slots[0]);
        g->stateGet = reinterpret_cast<RenderStateGetFn>(slots[1]);
        g->line = reinterpret_cast<LineFn>(slots[2]);
        g->triangle = reinterpret_cast<TriangleFn>(slots[3]);
        g->primitive = reinterpret_cast<PrimitiveFn>(slots[4]);
        g->indexed = reinterpret_cast<IndexedFn>(slots[5]);
        g->deviceAt.store(device, std::memory_order_release);
        Swap(device, device::kIm2DLine, reinterpret_cast<void*>(&Line));
        Swap(device, device::kIm2DTriangle, reinterpret_cast<void*>(&Triangle));
        Swap(device, device::kIm2DIndexed, reinterpret_cast<void*>(&Indexed));
        Swap(device, device::kIm2DPrimitive, reinterpret_cast<void*>(&Primitive));
        log::Line("widescreen: %s 2D draws go through the backend (RwDevice at %p)", told ? "again, the" : "the", reinterpret_cast<void*>(device));
        told = true;
    }
}

V2 Window(std::uintptr_t camera) { return *reinterpret_cast<const V2*>(camera + CurrentLayout().cameraViewWindow); }

void SetWindow(std::uintptr_t camera, const V2& window) { g->setViewWindow(reinterpret_cast<void*>(camera), &window); }

bool Same(const V2& a, const V2& b) { return a.x == b.x && a.y == b.y; }

float* Normal(int i) { return g->frustum + i * (g->frustumStride / static_cast<int>(sizeof(float))); }

bool FrustumIsOurs() {
    if (!g->frustumWidened) return false;
    for (int i = 0; i < kFrustumPlanes; ++i)
        if (std::memcmp(Normal(i), g->frustumOurs + i * 3, 3 * sizeof(float)) != 0) return false;
    return true;
}

// The game works its frustum out afresh each frame; a frustum that does not
// hold the widening is widened `k` times across.
void WidenFrustum(double k) {
    if (!g->frustum || FrustumIsOurs()) return;
    WidenNormals(g->frustum, g->frustumStride, k);
    for (int i = 0; i < kFrustumPlanes; ++i) std::memcpy(g->frustumOurs + i * 3, Normal(i), 3 * sizeof(float));
    g->frustumWidened = true;
}

void Say(bool on) {
    if (on) feature::On("widescreen");
    else feature::Off("widescreen", "Widescreen is off for this game, so it draws its picture as it would without HeadStart");
}

// A frustum_after that works out another camera's planes leaves these as they were, still ours.
void* __cdecl SetViewWindowAtSetter(void* camera, const V2* window);

void __fastcall FrustumAfter(void* self, void* /*edx*/) {
    // A change to the setting reaches the camera here, on the thread that draws: off puts the game's own
    // window back, on widens the last window the game set.
    const bool on = g->on.load(std::memory_order_relaxed);
    if (!g->camera.empty() && on != g->cameraOn) {
        g->cameraOn = on;
        const auto c = static_cast<std::uintptr_t>(live::Number(g->camera).value_or(0));
        if (c && g->sawWindow) {
            if (!on && g->widened == c) {
                g->setViewWindow(reinterpret_cast<void*>(c), &g->before);
                g->widened = 0;
                g->frustumK.store(1.0, std::memory_order_relaxed);
            } else if (on) {
                const V2 last = g->before;
                SetViewWindowAtSetter(reinterpret_cast<void*>(c), &last);
            }
        }
    }
    g_frustumOriginal(self);
    const double k = g->frustumK.load(std::memory_order_relaxed);
    if (k > 1.0) WidenFrustum(k);
}

// The screen's shape from the values the game keeps its size in, or 0 while they hold none.
double KeptScreenAspect() {
    const std::optional<double> w = live::Number(g->screenWidth), h = live::Number(g->screenHeight);
    if (w && h && *w > 0 && *h > 0) return *w / *h;
    if (!g->toldNoScreen) {
        g->toldNoScreen = true;
        log::Line("widescreen: %s and %s read %g by %g, not a screen's size; the 3D is drawn as the game draws it while they do",
                  g->screenWidth.c_str(), g->screenHeight.c_str(), w.value_or(-1), h.value_or(-1));
    }
    return 0;
}

// RwCameraSetViewWindow with [widescreen] camera: that camera's window is widened as the game sets it, and stays
// so until the game sets it again. The frustum's corners the game picks world sectors with, and the view matrix
// RenderWare builds from the window as the camera begins its update, are of the picture as it is drawn.
void* __cdecl SetViewWindowAtSetter(void* camera, const V2* window) {
    const auto c = reinterpret_cast<std::uintptr_t>(camera);
    if (!window || c != static_cast<std::uintptr_t>(live::Number(g->camera).value_or(0))) return g->setViewWindow(camera, window);
    // The camera's own widened window handed back to it is not widened twice.
    if (g->widened == c && Same(*window, g->ours)) return g->setViewWindow(camera, window);
    g->before = *window;
    g->sawWindow = true;
    if (!g->on.load(std::memory_order_relaxed)) {
        g->widened = 0;
        g->frustumK.store(1.0, std::memory_order_relaxed);
        return g->setViewWindow(camera, window);
    }
    const double aspect = KeptScreenAspect();
    const V2 wide = WidenedWindow(*window, aspect);
    if (Same(wide, *window)) {
        g->widened = 0;
        g->frustumK.store(1.0, std::memory_order_relaxed);
        if (g->toldWidened != -1 && aspect > 0) {
            g->toldWidened = -1;
            log::Line("widescreen: on a %.3f:1 screen the game's view window (%.4f by %.4f) is kept, the screen being no wider than it or than 4:3",
                      aspect, window->x, window->y);
        }
        return g->setViewWindow(camera, window);
    }
    g->widened = c;
    g->ours = wide;
    g->frustumK.store(static_cast<double>(wide.x) / window->x, std::memory_order_relaxed);
    if (g->toldWidened != 1) {
        g->toldWidened = 1;
        log::Line("widescreen: the game's view window (%.4f by %.4f) is widened to %.4f by %.4f for its %.3f:1 screen%s; the 2D is drawn as the "
                  "game draws it",
                  window->x, window->y, wide.x, wide.y, aspect, g->frustum ? ", and the frustum with it" : "");
    }
    return g->setViewWindow(camera, &wide);
}

void ListenForSetting(bool on) {
    Say(on);
    config::Listen([](const Config& c) {
        if (c.widescreen == g->on.exchange(c.widescreen)) return;
        log::Line("widescreen: Widescreen is now %s", c.widescreen ? "on" : "off");
        Say(c.widescreen);
    });
}

}  // namespace

void Start(const profile::Widescreen& w, bool on) {
    g = new State();
    g->on = on;
    g->frustumStride = w.frustumStride;
    if (!w.frustum.empty()) g->frustum = reinterpret_cast<float*>(live::AddressOf(w.frustum));
    if (!w.frustumAfter.empty()) {
        HookFunction(w.frustumAfter, reinterpret_cast<void*>(&FrustumAfter), reinterpret_cast<void*&>(g_frustumOriginal));
        log::Line("widescreen: the frustum is widened each time %s (%p) works it out", w.frustumAfter.c_str(),
                  reinterpret_cast<void*>(live::FunctionAddress(w.frustumAfter)));
    }
    if (!w.camera.empty()) {
        g->camera = w.camera;
        g->screenWidth = w.screenWidth;
        g->screenHeight = w.screenHeight;
        HookFunction(w.setViewWindow, reinterpret_cast<void*>(&SetViewWindowAtSetter), reinterpret_cast<void*&>(g->setViewWindow));
        log::Line("widescreen: %s's view window is widened to the screen's shape (%s by %s) as the game sets it through %s (%p)", w.camera.c_str(),
                  w.screenWidth.c_str(), w.screenHeight.c_str(), w.setViewWindow.c_str(),
                  reinterpret_cast<void*>(live::FunctionAddress(w.setViewWindow)));
        g->cameraOn = on;
        ListenForSetting(on);
        return;
    }
    g->setViewWindow = reinterpret_cast<State::SetViewWindowFn>(live::FunctionAddress(w.setViewWindow));
    g->engine = live::AddressOf(w.engine);
    g->device = w.device;
    g->blackSidesWhile = w.blackSidesWhile;
    if (!w.hud.empty()) HookFunction(w.hud, reinterpret_cast<void*>(&HudDetour), reinterpret_cast<void*&>(g_hudOriginal));
    if (!w.hudText.empty()) HookFunction(w.hudText, reinterpret_cast<void*>(&HudTextDetour), reinterpret_cast<void*&>(g_hudTextOriginal));
    log::Line("widescreen: views are widened through %s (%p)%s%s; the 2D draws wait for RenderWare's device", w.setViewWindow.c_str(),
              reinterpret_cast<void*>(g->setViewWindow), g->frustum ? ", with the frustum the game culls against" : "",
              w.hud.empty() ? "" : (", with what " + w.hud + " draws kept with the HUD").c_str());
    std::thread(Watch).detach();
    ListenForSetting(on);
}

bool Widen(std::uintptr_t camera) {
    if (!g) return false;
    if (!g->on.load(std::memory_order_relaxed)) {
        g->hudScale.store(1.0);
        return false;
    }
    const double aspect = ScreenAspect(camera);
    const V2 now = Window(camera);
    const bool ours = g->widened == camera && Same(now, g->ours);
    bool changed = false;
    if (!ours) {
        const V2 wide = WidenedWindow(now, aspect);
        if (Same(wide, now)) {
            // The 3D is drawn as the game draws it, so the 2D is not pulled in and the reticle is placed on the full width.
            g->hudScale.store(1.0);
            g->frustumK.store(1.0, std::memory_order_relaxed);
            if (g->toldWidened != -1 && aspect > 0) {
                g->toldWidened = -1;
                log::Line("widescreen: on a %.3f:1 screen the game's view window (%.4f by %.4f) is kept, the screen being no wider than it or than "
                          "4:3, and the 2D is drawn as the game draws it",
                          aspect, now.x, now.y);
            }
            return false;
        }
        g->widened = camera;
        g->before = now;
        SetWindow(camera, wide);
        g->ours = Window(camera);
        changed = true;
        if (g->toldWidened != 1) {
            g->toldWidened = 1;
            log::Line("widescreen: the game's view window (%.4f by %.4f) is widened to %.4f by %.4f for its %.3f:1 screen, and the 2D pulled in to the "
                      "middle 4:3",
                      now.x, now.y, g->ours.x, g->ours.y, aspect);
        }
    }
    g->hudScale.store(HudScaleForAspect(aspect, kDesigned));
    g->frustumK.store(static_cast<double>(g->ours.x) / g->before.x, std::memory_order_relaxed);
    WidenFrustum(static_cast<double>(g->ours.x) / g->before.x);
    return changed;
}

void CoverSides(std::uintptr_t camera) {
    if (!g || g->blackSidesWhile.empty() || g->widened != camera || !Same(Window(camera), g->ours)) return;
    const std::uintptr_t device = g->deviceAt.load(std::memory_order_acquire);
    if (!device) return;
    const profile::Path* because = nullptr;
    for (const profile::Path& b : g->blackSidesWhile) {
        const std::optional<bool> on = live::Truth(b);
        if (!on) {
            if (!g->toldBlackSidesUnread) {
                g->toldBlackSidesUnread = true;
                log::Line("widescreen: %s cannot be read, so it does not draw the sides black", b.text.c_str());
            }
            continue;
        }
        if (*on) {
            because = &b;
            break;
        }
    }
    if (!because) return;
    const std::uint32_t raster = mem::U32(camera + camera::kFrameBuffer);
    const auto w = *reinterpret_cast<const std::int32_t*>(raster + raster::kWidth);
    const auto h = *reinterpret_cast<const std::int32_t*>(raster + raster::kHeight);
    Im2DVertex bars[kSideBarVertices];
    const float nearZ = *reinterpret_cast<const float*>(device + device::kNearScreenZ);
    const int n = SideBars(w, h, HudScaleFor(w, h), nearZ, bars);
    if (!n) return;
    const int states[] = {kTextureRasterState, kZTestState, kZWriteState, kVertexAlphaState, kFogState, kCullModeState};
    const std::uintptr_t ours[] = {0, 0, 0, 0, 0, kCullNone};
    std::uintptr_t was[std::size(states)]{};
    for (std::size_t i = 0; i < std::size(states); ++i) {
        g->stateGet(states[i], &was[i]);
        g->stateSet(states[i], reinterpret_cast<void*>(ours[i]));
    }
    g->primitive(clip2d::kTriList, bars, n);
    for (std::size_t i = 0; i < std::size(states); ++i) g->stateSet(states[i], reinterpret_cast<void*>(was[i]));
    if (because != g->toldBlackSidesFor) {
        g->toldBlackSidesFor = because;
        log::Line("widescreen: the screen past the middle 4:3 is drawn black while %s", because->text.c_str());
    }
}

bool Narrow(std::uintptr_t camera) {
    if (!g || g->widened != camera) return false;
    g->widened = 0;
    const V2 now = Window(camera);
    if (!Same(now, g->ours)) return false;
    SetWindow(camera, g->before);
    return true;
}

float GameHalfWidth(float now) { return g && g->widened && now == g->ours.x ? g->before.x : now; }

V2 GameWindow(std::uintptr_t camera, const V2& now) { return g && g->widened == camera && Same(now, g->ours) ? g->before : now; }

double HudScale() { return g && g->hudScale.load() >= 0 ? g->hudScale.load() : 1.0; }

}  // namespace uht::rw::widescreen
