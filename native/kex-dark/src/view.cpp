// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "discover.h"
#include "kex_math.h"
#include "raycast.h"

namespace uht::kexdark::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

// The world render and the crosshair's draw read only globals (discover.h
// Core, Crosshair); the detours still hand on the four argument registers and
// the result register, so they change nothing the game passes either way.
using Fn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
// r_set_view_position(eye vector, angles).
using SetupFn = void (*)(const float*, const std::uint16_t*);
// The 3D library's zoom setter (discover.h View::zoomSet).
using ZoomSetFn = void (*)(float);

Fn g_render = nullptr;
Fn g_crosshair = nullptr;
SetupFn g_setup = nullptr;
ZoomSetFn g_zoomSet = nullptr;

// The aim is traced this far down the clean view (about 90 m).
constexpr double kAimReachUnits = 300.0;
constexpr double kFixed = 65536.0;
// A place written to the screen is kept within this many pixels either way,
// inside both a 16-bit crosshair centre and a 16.16 pick point.
constexpr double kScreenLimit = 30000.0;

struct Frame {
    std::uintptr_t camera = 0;
    V3 eye;
    Angles angles;
    double zoom = 1;   // the camera's zoom times the game's FOV scale
    double scale = 1;  // the game's FOV scale
};

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    // The frame's views: the clean one and, while posed, the drawn one.
    Frame clean;
    bool posed = false;
    V3 drawnEye;
    Angles drawnAngles;
    // The interpolated eye as the game left it, and as the lean was written onto it.
    float cleanInterpolated[3] = {}, drawnInterpolated[3] = {};
    // The 3D library's zoom and ratio as the player's view is drawn with in
    // this frame's world render; 0 until its zoom has been set.
    double drawnZoom = 0, drawnRatio = 0;
    bool inRender = false, viewKept = false, zoomKept = false;
    std::uint16_t drawnAnglesAsSet[3] = {};
    // Where the clean aim meets the level, or its direction when it meets nothing.
    V3 aim;
    bool aimAtInfinity = false;
    bool aimKnown = false;
    bool loggedFirst = false, loggedCrosshair = false, loggedPick = false, loggedNoService = false, loggedView = false,
         loggedNoView = false, loggedNoZoom = false;
    struct PickMove {
        std::int32_t* x = nullptr;
        std::int32_t* y = nullptr;
        std::int32_t savedX = 0, savedY = 0, wroteX = 0, wroteY = 0;
    } pick;
    bool movesPick = false;
    std::string lastHeld;
};
State* g = nullptr;

const found::Found& F() { return found::Get(); }

template <class T>
T At(std::uintptr_t a) {
    return *reinterpret_cast<const T*>(a);
}

float* Eye(std::uintptr_t camera) { return reinterpret_cast<float*>(camera + F().core.camera.eye); }
std::uint16_t* AngleWords(std::uintptr_t camera) { return reinterpret_cast<std::uint16_t*>(camera + F().core.camera.angles); }

void WriteCamera(std::uintptr_t camera, const V3& eye, const Angles& angles) {
    float* e = Eye(camera);
    e[0] = static_cast<float>(eye.x);
    e[1] = static_cast<float>(eye.y);
    e[2] = static_cast<float>(eye.z);
    std::uint16_t* a = AngleWords(camera);
    a[0] = angles.bank;
    a[1] = angles.pitch;
    a[2] = angles.heading;
}

Frame ReadFrame(std::uintptr_t camera) {
    Frame f;
    f.camera = camera;
    const float* e = Eye(camera);
    f.eye = {e[0], e[1], e[2]};
    const std::uint16_t* a = AngleWords(camera);
    f.angles = {a[0], a[1], a[2]};
    f.scale = At<float>(F().core.zoomScale);
    f.zoom = At<float>(camera + found::kCameraZoom) * f.scale;
    return f;
}

// Why the head pose is held off: a camera that is not the player's, the
// player dead, or the interface cursor up.
std::string HeldBy() {
    const found::Found& f = F();
    const std::uintptr_t camera = g->clean.camera;
    if (At<std::int32_t>(camera + f.core.camera.mode) != 0 ||
        At<std::int32_t>(camera + f.core.camera.object) != At<std::int32_t>(f.core.playerObject))
        return "the view is a camera other than the player's own (a remote or scripted camera, or one the player looks through)";
    if (f.mode.value) {
        const std::uintptr_t holder = At<std::uintptr_t>(f.mode.value->holder);
        if (holder && At<std::int32_t>(holder + f.mode.value->offset) == f.mode.value->dead) return "the player is dead";
    }
    if (f.cursor.value && At<std::uint8_t>(f.cursor.value->flag)) return "the interface cursor is up (the inventory and the other panels)";
    return {};
}

std::string HeldAndNoted() {
    std::string held = HeldBy();
    if (held != g->lastHeld) {
        if (held.empty()) log::Line("view: the head pose applies");
        else log::Line("view: the head pose is held off: %s", held.c_str());
        g->lastHeld = held;
    }
    return held;
}

void LogFirst(const Frame& f, const Rot& rotation) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    const Axes a = dark::AxesOf(f.angles);
    log::Line("view: first frame, camera %p mode %d on object %d (the player is %d), eye (%.2f %.2f %.2f), angles bank %u pitch %u "
              "heading %u, forward (%.3f %.3f %.3f), pitch %.1f yaw %.1f roll %.1f, zoom %.3f (%.1f degrees wide at 4:3)",
              reinterpret_cast<void*>(f.camera), At<std::int32_t>(f.camera + F().core.camera.mode),
              At<std::int32_t>(f.camera + F().core.camera.object), At<std::int32_t>(F().core.playerObject), f.eye.x, f.eye.y, f.eye.z,
              f.angles.bank, f.angles.pitch, f.angles.heading, a.forward.x, a.forward.y, a.forward.z, rotation.pitch, rotation.yaw,
              rotation.roll, f.zoom, dark::FovX43Deg(f.zoom));
}

// Where the clean aim meets the level's walls; past them it is taken at
// infinity. Objects are not in the raycast, so the aim passes through a door
// or a crate to the wall behind it.
void TraceAim() {
    g->aimKnown = false;
    if (!F().raycast.value) return;
    const V3 forward = dark::AxesOf(g->clean.angles).forward;
    const raycast::Hit hit = raycast::Cast(*F().raycast.value, g->clean.eye, g->clean.eye + forward * kAimReachUnits);
    if (!hit.queried) {
        if (!g->loggedNoService) log::Line("view: the portal service is not up, so the aim is not traced: no crosshair and no pick");
        g->loggedNoService = true;
        return;
    }
    g->aimAtInfinity = !hit.hit;
    g->aim = hit.hit ? hit.at : forward;
    g->aimKnown = true;
}

bool AimOnScreen(double cx, double cy, double& x, double& y) {
    return g->aimKnown && OnScreen(g->aim, g->aimAtInfinity, g->drawnEye, g->drawnAngles, g->drawnZoom, g->drawnRatio, cx, cy, x, y);
}

void Pose(std::uintptr_t camera) {
    g->clean = ReadFrame(camera);
    g->posed = false;
    Vec3 location{};
    Rot rotation{};
    dark::ToShared(g->clean.eye, g->clean.angles, location, rotation);
    LogFirst(g->clean, rotation);
    g->applier->SetZoomBase(dark::FovX43Deg(g->clean.scale), "the game's FOV setting");
    g->applier->Compute(camera, location, rotation, dark::FovX43Deg(g->clean.zoom), HeldAndNoted, g->lean);
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    g->drawnEye = dark::FromSharedPoint(location);
    g->drawnAngles = dark::AnglesFromShared(rotation);
    WriteCamera(camera, g->drawnEye, g->drawnAngles);
    float* interpolated = reinterpret_cast<float*>(camera + F().core.camera.interpolatedEye);
    std::copy(interpolated, interpolated + 3, g->cleanInterpolated);
    g->drawnInterpolated[0] = interpolated[0] = static_cast<float>(interpolated[0] + (g->drawnEye.x - g->clean.eye.x));
    g->drawnInterpolated[1] = interpolated[1] = static_cast<float>(interpolated[1] + (g->drawnEye.y - g->clean.eye.y));
    g->drawnInterpolated[2] = interpolated[2] = static_cast<float>(interpolated[2] + (g->drawnEye.z - g->clean.eye.z));
    g->posed = true;
    TraceAim();
}

// The clean view back, unless the game wrote the camera during the draw.
void Restore(std::uintptr_t camera) {
    const float* e = Eye(camera);
    const std::uint16_t* a = AngleWords(camera);
    const bool ours = e[0] == static_cast<float>(g->drawnEye.x) && e[1] == static_cast<float>(g->drawnEye.y) &&
                      e[2] == static_cast<float>(g->drawnEye.z) && a[0] == g->drawnAngles.bank && a[1] == g->drawnAngles.pitch &&
                      a[2] == g->drawnAngles.heading;
    if (ours) WriteCamera(camera, g->clean.eye, g->clean.angles);
    float* interpolated = reinterpret_cast<float*>(camera + F().core.camera.interpolatedEye);
    if (std::equal(interpolated, interpolated + 3, g->drawnInterpolated)) std::copy(g->cleanInterpolated, g->cleanInterpolated + 3, interpolated);
}

std::int32_t ToFixed(double pixels) { return static_cast<std::int32_t>(std::lround(std::clamp(pixels, -kScreenLimit, kScreenLimit) * kFixed)); }

// The frob pick is scored inside the world render, after the player's view
// is set up and its zoom set, against a point on the screen, so for the posed
// render that point is where the clean aim shows: the pick takes what is
// drawn on the aim, as the clean view would. With no aim on the drawn screen the point is put far
// off it, and nothing is picked. Only while the pose applies: while it eases
// out for the interface cursor, the point is the mouse's.
void MovePick() {
    State::PickMove& m = g->pick;
    m = {};
    if (!g->posed || !g->lastHeld.empty() || !g->movesPick) return;
    m.x = reinterpret_cast<std::int32_t*>(F().pick.value->x);
    m.y = reinterpret_cast<std::int32_t*>(F().pick.value->y);
    m.savedX = *m.x;
    m.savedY = *m.y;
    const double cx = m.savedX / kFixed, cy = m.savedY / kFixed;
    double x = 0, y = 0;
    if (!AimOnScreen(cx, cy, x, y)) {
        x = -8 * cx;
        y = -8 * cy;
    }
    m.wroteX = *m.x = ToFixed(x);
    m.wroteY = *m.y = ToFixed(y);
    if (!g->loggedPick) {
        g->loggedPick = true;
        log::Line("view: the frob pick looks at (%.1f, %.1f) on the drawn screen, off its point (%.1f, %.1f)", x, y, cx, cy);
    }
}

void RestorePick() {
    const State::PickMove& m = g->pick;
    if (m.x && *m.x == m.wroteX && *m.y == m.wroteY) {
        *m.x = m.savedX;
        *m.y = m.savedY;
    }
    g->pick = {};
}

// The view setup, for every view the 3D library draws. The first call inside
// the world render with the angles the render was handed is the player's
// view.
void SetupView(const float* eye, const std::uint16_t* angles) {
    g_setup(eye, angles);
    if (!g->inRender || g->viewKept || !angles || angles[0] != g->drawnAnglesAsSet[0] || angles[1] != g->drawnAnglesAsSet[1] ||
        angles[2] != g->drawnAnglesAsSet[2])
        return;
    g->viewKept = true;
}

// The zoom setter. Its first call after the player's view is set up sets that
// view's zoom, and the context then holds what the picture is drawn with:
// they are kept for the aim, then the pick is moved.
void SetZoom(float zoom) {
    g_zoomSet(zoom);
    if (!g->inRender || !g->viewKept || g->zoomKept) return;
    g->zoomKept = true;
    const found::View& v = *F().view.value;
    const std::uintptr_t context = At<std::uintptr_t>(v.context);
    g->drawnZoom = At<float>(context + v.zoom);
    g->drawnRatio = At<float>(context + v.ratio);
    if (!g->loggedView) {
        g->loggedView = true;
        log::Line("view: the player's view is drawn at zoom %.4f and ratio %.4f (the camera's zoom times the FOV scale is %.4f)",
                  g->drawnZoom, g->drawnRatio, g->clean.zoom);
    }
    MovePick();
}

std::uintptr_t RenderFrame(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const std::uintptr_t camera = At<std::uintptr_t>(F().core.playerCamera);
    if (!camera) {
        g->posed = false;
        return g_render(a, b, c, d);
    }
    Pose(camera);
    const std::uint16_t* angles = AngleWords(camera);
    std::copy(angles, angles + 3, g->drawnAnglesAsSet);
    g->drawnZoom = g->drawnRatio = 0;
    g->viewKept = g->zoomKept = false;
    g->inRender = true;
    const std::uintptr_t r = g_render(a, b, c, d);
    g->inRender = false;
    if (g->posed && F().view.value && !g->viewKept && !g->loggedNoView) {
        g->loggedNoView = true;
        log::Line("view: the world render set up no view with the player's angles, so this frame draws no crosshair and moves no pick");
    }
    if (g->posed && F().view.value && g->viewKept && !g->zoomKept && !g->loggedNoZoom) {
        g->loggedNoZoom = true;
        log::Line("view: the world render set the player's view up but set no zoom after it, so this frame draws no crosshair and moves "
                  "no pick");
    }
    RestorePick();
    if (g->posed) Restore(camera);
    return r;
}

// The crosshair, drawn round the screen's centre, is drawn round where the
// clean aim shows on the drawn screen instead, for this one draw. With no aim
// on the drawn screen it is not drawn.
std::uintptr_t CrosshairDraw(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    if (!g->posed) return g_crosshair(a, b, c, d);
    auto* centre = reinterpret_cast<std::int16_t*>(F().crosshair.value->centre);
    const std::int16_t cx = centre[0], cy = centre[1];
    double x = 0, y = 0;
    if (!AimOnScreen(cx, cy, x, y)) return 0;
    centre[0] = static_cast<std::int16_t>(std::lround(std::clamp(x, -kScreenLimit, kScreenLimit)));
    centre[1] = static_cast<std::int16_t>(std::lround(std::clamp(y, -kScreenLimit, kScreenLimit)));
    if (!g->loggedCrosshair) {
        g->loggedCrosshair = true;
        log::Line("view: the crosshair is drawn at (%d, %d), off the centre (%d, %d), on the aim %s", centre[0], centre[1], cx, cy,
                  g->aimAtInfinity ? "at infinity" : "where it meets the level");
    }
    const std::uintptr_t r = g_crosshair(a, b, c, d);
    centre[0] = cx;
    centre[1] = cy;
    return r;
}

struct MadeHook {
    void* target;
    const char* what;
};
std::vector<MadeHook> g_madeHooks;

// Makes the hook, off until EnableHooks.
template <class Fn>
void Hook(std::uintptr_t target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(reinterpret_cast<void*>(target), detour, reinterpret_cast<void**>(&original), what);
    g_madeHooks.push_back({reinterpret_cast<void*>(target), what});
}

// Every hook made, turned on in the order they were made. One that fails turns
// those already on off again, so the view is not posed by a backend that did not start.
void EnableHooks() {
    auto& hm = hooks::HookManager::Instance();
    for (const MadeHook& h : g_madeHooks) {
        if (const auto s = hm.EnableHook(h.target); s != hooks::HookStatus::Ok) {
            const auto off = hm.DisableAllHooks();
            throw std::runtime_error(std::string("cannot enable the hook on ") + h.what + ": " + hooks::HookStatusToString(s) +
                                     (off == hooks::HookStatus::Ok ? "" : std::string("; the hooks already on could not be turned off: ") +
                                                                              hooks::HookStatusToString(off)));
        }
        log::Line("view: hooked %s at %p", h.what, h.target);
    }
}

std::string AimOff() {
    if (!F().raycast.value) return "the raycast the aim is traced with was not found: " + F().raycast.why;
    if (!F().view.value) return "the 3D library's view the aim is put on the screen with was not found: " + F().view.why;
    return {};
}

// Why the frob pick is not moved onto the clean aim, as CrosshairOff. "" when it is.
std::string PickOff() {
    if (!F().pick.value) return F().pick.why;
    return AimOff();
}

}  // namespace

std::string CrosshairOff() {
    if (!F().crosshair.value) return F().crosshair.why;
    return AimOff();
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    g->movesPick = PickOff().empty();
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    Hook(F().core.renderFrame, reinterpret_cast<void*>(&RenderFrame), g_render, "the world render");
    if (F().view.value) {
        Hook(F().view.value->setup, reinterpret_cast<void*>(&SetupView), g_setup, "the view setup");
        Hook(F().view.value->zoomSet, reinterpret_cast<void*>(&SetZoom), g_zoomSet, "the zoom setter");
    }
    if (const std::string why = CrosshairOff(); why.empty())
        Hook(F().crosshair.value->draw, reinterpret_cast<void*>(&CrosshairDraw), g_crosshair, "the crosshair's draw");
    else if (!F().crosshair.lacks && profile.crosshair.rfind("backend:", 0) == 0) uht::hold::Missing("crosshair", why);
    EnableHooks();
    if (!g->movesPick) log::Line("view: the frob pick takes what is drawn at the screen's centre, not on the clean aim: %s", PickOff().c_str());
}

}  // namespace uht::kexdark::view
