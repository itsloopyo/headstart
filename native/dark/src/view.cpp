// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "dark_math.h"
#include "discover.h"
#include "world.h"

namespace uht::dark::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using VoidFn = std::uintptr_t(__cdecl*)();

VoidFn g_render = nullptr;
VoidFn g_crosshair = nullptr;

// The aim is traced this far down the clean view (about 90 m), in steps of a
// quarter of a foot, and the solid it meets is found to a hundredth of one.
constexpr double kAimReachUnits = 300.0;
constexpr double kAimStepUnits = 0.25;
constexpr double kAimPrecisionUnits = 0.01;
constexpr double kFixed = 65536.0;
// A point the crosshair or the pick is moved to is put no further out than
// this, in pixels, inside the 16-bit numbers the crosshair's centre is kept in.
constexpr double kScreenReach = 30000.0;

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
    // NewDark's widescreen_lock_hfov: the screen's width keeps the 4:3 FOV,
    // instead of its height.
    bool lockHfov = false;
    // The frame's views: the clean one and, while posed, the drawn one.
    Frame clean;
    bool posed = false;
    V3 drawnEye;
    Angles drawnAngles;
    // Where the clean aim meets the level, or its direction when it meets nothing.
    V3 aim;
    bool aimAtInfinity = false;
    bool aimKnown = false;
    bool loggedFirst = false, loggedCrosshair = false, loggedPick = false;
    bool aimFailed = false;
    // The pick's point is moved onto the clean aim: fixed at Install, as what
    // was found is.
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

Frame ReadFrame(std::uintptr_t camera) {
    Frame f;
    f.camera = camera;
    const float* e = Eye(camera);
    f.eye = {e[0], e[1], e[2]};
    const std::uint16_t* a = AngleWords(camera);
    f.angles = {a[0], a[1], a[2]};
    const std::uintptr_t scale = F().core.zoomScale;
    f.scale = scale ? At<float>(scale) : 1.0;
    f.zoom = At<float>(camera + F().core.camera.zoom) * f.scale;
    return f;
}

// Why the head pose is held off: a camera that is not the player's, the
// player dead, or System Shock 2's interface cursor up.
std::string HeldBy() {
    const found::Found& f = F();
    const std::uintptr_t camera = g->clean.camera;
    const found::CameraLayout& layout = f.core.camera;
    if (At<std::int32_t>(camera + layout.mode) != layout.attached ||
        At<std::int32_t>(camera + layout.object) != At<std::int32_t>(f.core.playerObject))
        return "the view is a camera other than the player's own (a remote or scripted camera, or one the player looks through)";
    const std::uintptr_t holder = At<std::uintptr_t>(f.mode.value->holder);
    if (holder && At<std::int32_t>(holder + f.mode.value->offset) == f.mode.value->dead) return "the player is dead";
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
    const Axes a = AxesOf(f.angles);
    log::Line("view: first frame, camera %p mode %d on object %d (the player is %d), eye (%.2f %.2f %.2f), angles bank %u pitch %u "
              "heading %u, forward (%.3f %.3f %.3f), pitch %.1f yaw %.1f roll %.1f, zoom %.3f (%.1f degrees wide at 4:3)",
              reinterpret_cast<void*>(f.camera), At<std::int32_t>(f.camera + F().core.camera.mode),
              At<std::int32_t>(f.camera + F().core.camera.object), At<std::int32_t>(F().core.playerObject), f.eye.x, f.eye.y, f.eye.z,
              f.angles.bank, f.angles.pitch, f.angles.heading, a.forward.x, a.forward.y, a.forward.z, rotation.pitch, rotation.yaw,
              rotation.roll, f.zoom, FovX43Deg(f.zoom));
}

// Where the clean aim meets the level. A trace that cannot start (the eye in
// the level's solid) leaves the frame with no aim: no crosshair is drawn and
// nothing is picked.
void TraceAim() {
    g->aimKnown = false;
    if (!F().cell.value) return;
    const V3 forward = AxesOf(g->clean.angles).forward;
    const auto hit = world::FirstSolid(*F().cell.value, g->clean.eye, forward, kAimReachUnits, kAimStepUnits, kAimPrecisionUnits);
    if (!hit) {
        if (!g->aimFailed) log::Line("view: the eye is in the level's solid, so the aim is not traced: no crosshair and no pick");
        g->aimFailed = true;
        return;
    }
    if (g->aimFailed) log::Line("view: the aim is traced again");
    g->aimFailed = false;
    g->aimAtInfinity = *hit >= kAimReachUnits;
    g->aim = g->aimAtInfinity ? forward : g->clean.eye + forward * *hit;
    g->aimKnown = true;
}

bool AimOnScreen(double cx, double cy, double& x, double& y) {
    return g->aimKnown && OnScreen(g->aim, g->aimAtInfinity, g->drawnEye, g->drawnAngles, g->clean.zoom, g->lockHfov, cx, cy, x, y);
}

void Pose(std::uintptr_t camera) {
    g->clean = ReadFrame(camera);
    g->posed = false;
    Vec3 location{};
    Rot rotation{};
    ToShared(g->clean.eye, g->clean.angles, location, rotation);
    LogFirst(g->clean, rotation);
    g->applier->SetZoomBase(FovX43Deg(g->clean.scale), "the game's FOV setting");
    g->applier->Compute(camera, location, rotation, FovX43Deg(g->clean.zoom), HeldAndNoted, g->lean);
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    g->drawnEye = FromSharedPoint(location);
    g->drawnAngles = AnglesFromShared(rotation);
    float* e = Eye(camera);
    e[0] = static_cast<float>(g->drawnEye.x);
    e[1] = static_cast<float>(g->drawnEye.y);
    e[2] = static_cast<float>(g->drawnEye.z);
    std::uint16_t* a = AngleWords(camera);
    a[0] = g->drawnAngles.bank;
    a[1] = g->drawnAngles.pitch;
    a[2] = g->drawnAngles.heading;
    g->posed = true;
    TraceAim();
}

// The clean view back, unless the game wrote the camera during the draw.
void Restore(std::uintptr_t camera) {
    float* e = Eye(camera);
    std::uint16_t* a = AngleWords(camera);
    const bool ours = e[0] == static_cast<float>(g->drawnEye.x) && e[1] == static_cast<float>(g->drawnEye.y) &&
                      e[2] == static_cast<float>(g->drawnEye.z) && a[0] == g->drawnAngles.bank && a[1] == g->drawnAngles.pitch &&
                      a[2] == g->drawnAngles.heading;
    if (!ours) return;
    e[0] = static_cast<float>(g->clean.eye.x);
    e[1] = static_cast<float>(g->clean.eye.y);
    e[2] = static_cast<float>(g->clean.eye.z);
    a[0] = g->clean.angles.bank;
    a[1] = g->clean.angles.pitch;
    a[2] = g->clean.angles.heading;
}

std::int32_t ToFixed(double pixels) { return static_cast<std::int32_t>(std::lround(std::clamp(pixels, -kScreenReach, kScreenReach) * kFixed)); }

// The frob pick is scored inside the world render against a point on the
// screen, so for the posed render that point is where the clean aim shows:
// the pick takes what is drawn on the aim, as the clean view would. With no
// aim on the drawn screen the point is put far off it, and nothing is picked.
// Only while the pose applies: while it eases out for the interface cursor,
// the point is the mouse's.
struct PickMove {
    std::int32_t* x = nullptr;
    std::int32_t* y = nullptr;
    std::int32_t savedX = 0, savedY = 0, wroteX = 0, wroteY = 0;
};

PickMove MovePick() {
    PickMove m;
    if (!g->posed || !g->lastHeld.empty() || !g->movesPick) return m;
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
    return m;
}

void RestorePick(const PickMove& m) {
    if (!m.x || *m.x != m.wroteX || *m.y != m.wroteY) return;
    *m.x = m.savedX;
    *m.y = m.savedY;
}

std::uintptr_t __cdecl RenderFrame() {
    const std::uintptr_t camera = At<std::uintptr_t>(F().core.playerCamera);
    if (!camera) {
        g->posed = false;
        return g_render();
    }
    Pose(camera);
    const PickMove pick = MovePick();
    const std::uintptr_t r = g_render();
    RestorePick(pick);
    if (g->posed) Restore(camera);
    return r;
}

// System Shock 2's crosshair, drawn round the screen's centre, is drawn round
// where the clean aim shows on the drawn screen instead, for this one draw.
// With no aim on the drawn screen it is not drawn.
std::uintptr_t __cdecl CrosshairDraw() {
    if (!g->posed) return g_crosshair();
    auto* centre = reinterpret_cast<std::int16_t*>(F().crosshair.value->centre);
    const std::int16_t cx = centre[0], cy = centre[1];
    double x = 0, y = 0;
    if (!AimOnScreen(cx, cy, x, y)) return 0;
    centre[0] = static_cast<std::int16_t>(std::lround(std::clamp(x, -kScreenReach, kScreenReach)));
    centre[1] = static_cast<std::int16_t>(std::lround(std::clamp(y, -kScreenReach, kScreenReach)));
    if (!g->loggedCrosshair) {
        g->loggedCrosshair = true;
        log::Line("view: the crosshair is drawn at (%d, %d), off the centre (%d, %d), on the aim %s", centre[0], centre[1], cx, cy,
                  g->aimAtInfinity ? "at infinity" : "where it meets the level");
    }
    const std::uintptr_t r = g_crosshair();
    centre[0] = cx;
    centre[1] = cy;
    return r;
}

// Whether a NewDark setting is on in one of the game's config files: a line
// whose first word is `key`, not commented out with ';'.
bool ConfigSays(const std::wstring& gameDir, const char* key) {
    for (const wchar_t* file : {L"cam_ext.cfg", L"cam.cfg"}) {
        std::ifstream in(gameDir + L"\\" + file);
        std::string line;
        while (std::getline(in, line)) {
            const std::size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] == ';') continue;
            const std::size_t end = line.find_first_of(" \t\r", start);
            std::string word = line.substr(start, end == std::string::npos ? std::string::npos : end - start);
            std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (word == key) return true;
        }
    }
    return false;
}

// Why the frob pick is not moved onto the clean aim: the pick's screen point,
// or the cell lookup the aim is traced with, was not found. "" when it is.
std::string PickOff() {
    if (!F().pick.value) return F().pick.why;
    if (!F().cell.value) return "the cell lookup the aim is traced with was not found: " + F().cell.why;
    return {};
}

struct MadeHook {
    void* target;
    const char* what;
};
std::vector<MadeHook> g_madeHooks;

// Makes the hook, off until EnableHooks.
template <class Fn>
void Hook(std::uintptr_t target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, &original, what);
    g_madeHooks.push_back({reinterpret_cast<void*>(target), what});
}

// Every hook made, turned on in the order they were made. One that fails turns
// those already on off again.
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

}  // namespace

std::string CrosshairOff() {
    if (!F().crosshair.value) return F().crosshair.why;
    if (!F().cell.value) return "the cell lookup the aim is traced with was not found: " + F().cell.why;
    return {};
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean, const std::wstring& gameDir) {
    g = new State();
    g->lean = lean;
    g->movesPick = PickOff().empty();
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    g->lockHfov = ConfigSays(gameDir, "widescreen_lock_hfov");
    log::Line("view: the aim is put on a screen whose %s keeps the 4:3 FOV", g->lockHfov ? "width" : "height");
    cameraunlock::hooks::InitializeHooksOrThrow();
    Hook(F().core.renderFrame, reinterpret_cast<void*>(&RenderFrame), g_render, "the world render");
    if (const std::string why = CrosshairOff(); why.empty())
        Hook(F().crosshair.value->draw, reinterpret_cast<void*>(&CrosshairDraw), g_crosshair, "the crosshair's draw");
    else if (!F().crosshair.lacks && profile.crosshair.rfind("backend:", 0) == 0) uht::hold::Missing("crosshair", why);
    EnableHooks();
    if (const std::string why = PickOff(); !why.empty())
        log::Line("view: the frob pick takes what is drawn at the screen's centre, not on the clean aim: %s", why.c_str());
}

}  // namespace uht::dark::view
