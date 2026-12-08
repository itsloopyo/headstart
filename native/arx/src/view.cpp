// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "arx_math.h"
#include "discover.h"
#include "world.h"

namespace uht::arx::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

// The frame's render is a member of the DANAE class (the exe's RTTI name)
// with no arguments, so `this` comes in ECX; a __fastcall detour takes it
// there, and EDX rides along unused.
using RenderFn = std::uintptr_t(__fastcall*)(void*, void*);
using ActivateFn = std::uintptr_t(__cdecl*)(void*);
// The engine's bitmap draw: (device, x, y, width, height, z, texture, colour).
using DrawBitmapFn = std::uintptr_t(__cdecl*)(void*, float, float, float, float, float, void*, std::uint32_t);
// The object pick: (a screen point of two shorts, a flag).
using PickAtFn = std::uintptr_t(__cdecl*)(void*, long);

RenderFn g_render = nullptr;
ActivateFn g_activate = nullptr;
DrawBitmapFn g_drawBitmap = nullptr;
PickAtFn g_pickAt = nullptr;

// The head's roll on what the engine draws with no roll of its own
// (discover.h, Roll): each projection's screen point is turned about the
// screen's centre once it is made, and the view matrix the rooms are drawn
// through is turned with them, while the frame's render draws the player's
// posed camera. The roll is the camera's own angle, the head's roll
// on top of the game's, read where it is drawn, so the earthquake's roll
// shake, which the roll-aware projections draw, is drawn by all of them.
using ProjectFn = void(__cdecl*)(void*, float*);
using ViewMatrixFn = long(__cdecl*)(float*, const void*, const void*, const void*);
ProjectFn g_project[found::kMostRollSites] = {};
void* g_portal[found::kMostRollSites] = {};
void* g_object = nullptr;
ViewMatrixFn g_viewMatrix = nullptr;

// A change to the camera during the frame below this, in units and degrees, is
// taken as the earthquake shake, which adds up to intensity / 200 each way;
// anything larger, the game putting the camera somewhere. A quake stronger
// than 2000 is taken that way too, and the drawn view is left on the camera
// until the game fills it from the player at the next frame.
constexpr double kShake = 10.0;

// The pick's point is two shorts; the aim is put no further out than this.
constexpr double kPickReach = 30000.0;

struct Point2 {
    std::int16_t x = 0, y = 0;
};

// Where the clean aim showed on the last drawn frame's screen.
enum class AimShown { NotPosed, On, Off };

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    bool inRender = false;
    bool computed = false;  // this frame's pose has been worked out
    bool posed = false;     // and is on the camera
    std::uintptr_t camera = 0;
    V3 cleanEye, drawnEye;
    float cleanAngles[3] = {};
    float drawnAngles[3] = {};
    AimShown shown = AimShown::NotPosed;
    double aimX = 0, aimY = 0;
    // The roll's sites are hooked, so the camera's roll angle carries the head's.
    bool rolls = false;
    float rollDeg = 0;
    ScreenRoll roll;
    // What the first frame drawn with a roll turned, for the log.
    unsigned rolledPoints = 0, rolledPortals = 0, rolledVertices = 0, rolledViews = 0;
    bool loggedRoll = false;
    bool loggedFirst = false, loggedCrosshair = false, loggedPick = false, loggedHidden = false, loggedMoved = false;
    bool aimFailed = false;
    // The crosshair or the pick is moved onto the clean aim: fixed at Install,
    // as what was found is.
    bool placesAim = false;
    std::string lastHeld;
};
State* g = nullptr;

const found::Found& F() { return found::Get(); }

template <class T>
T& At(std::uintptr_t a) {
    return *reinterpret_cast<T*>(a);
}

const found::CameraLayout& Layout() { return F().core.layout; }

float* Eye(std::uintptr_t camera) { return &At<float>(camera + Layout().eye); }
float* AngleFloats(std::uintptr_t camera) { return &At<float>(camera + Layout().angles); }

// Why the head pose is held off, from the game's own state.
std::string HeldBy() {
    const found::Found& f = F();
    const float* camera = AngleFloats(g->camera);
    const float* player = &At<float>(f.core.playerAngles);
    // In first person the game copies the player's angles into the camera,
    // bit for bit, every frame; every view that is not his eye writes others.
    // arx-fatalis-headtracking src/game_state.cpp:24-45.
    if (At<std::int32_t>(f.core.otherView) != 0 || camera[0] != player[0] || camera[1] != player[1] || camera[2] != player[2])
        return "the view is not the player's eye (the death camera, a conversation or a scripted camera)";
    if (At<std::int32_t>(f.controls.value->blocked) != 0)
        return "the game has taken the player's controls (a scripted scene, or the player has died)";
    if (At<std::uint16_t>(f.controls.value->interface) & f.controls.value->panels) return "the book, the inventory, a note or a stealing window is open";
    if (At<std::int32_t>(f.cinemascope.value->flag) != 0) return "a cinematic is playing";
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

Angles CleanAngles() { return {g->cleanAngles[0], g->cleanAngles[1]}; }
Angles DrawnAngles() { return {g->drawnAngles[0], g->drawnAngles[1]}; }

// Where the clean aim meets the level or an object, put on the drawn screen.
// The line is traced out to the camera's far plane; a line that meets nothing leaves the
// aim at infinity along the clean view.
void PlaceAim() {
    g->shown = AimShown::Off;
    if (!g->placesAim) return;
    const V3 forward = Forward(CleanAngles());
    const double reach = At<float>(g->camera + Layout().depth);
    const std::int32_t* centre = &At<std::int32_t>(g->camera + Layout().centre);
    if (!(reach > 1.0) || centre[0] <= 0 || centre[1] <= 0) {
        if (!g->aimFailed) log::Line("view: the camera has no far plane or screen centre yet, so the aim is not placed");
        g->aimFailed = true;
        return;
    }
    if (g->aimFailed) log::Line("view: the aim is placed again");
    g->aimFailed = false;
    const world::Scene scene = world::SceneNow(*F().level.value, F().objects.value ? &*F().objects.value : nullptr);
    const world::Trace trace = world::Distance(scene, g->cleanEye, forward, reach, world::Stops::Sight);
    const bool atInfinity = !trace.hit;
    const V3 aim = atInfinity ? forward : g->cleanEye + forward * *trace.hit;
    const double scale = ProjectionScale(At<float>(g->camera + Layout().focal), centre[1]);
    double x = 0, y = 0;
    if (!OnScreen(aim, atInfinity, g->drawnEye, DrawnAngles(), scale, centre[0], centre[1], x, y)) return;
    if (g->rolls) ScreenRoll(g->drawnAngles[2]).TurnAbout(x, y, centre[0], centre[1]);
    g->aimX = x;
    g->aimY = y;
    g->shown = AimShown::On;
}

void Pose() {
    const std::uintptr_t camera = g->camera;
    const float* e = Eye(camera);
    const float* a = AngleFloats(camera);
    g->cleanEye = {e[0], e[1], e[2]};
    for (int i = 0; i < 3; ++i) g->cleanAngles[i] = a[i];
    Vec3 location = ToSharedPoint(g->cleanEye);
    const Rot cleanRotation = ToSharedRotation(CleanAngles());
    Rot rotation = cleanRotation;
    const double focal = At<float>(camera + Layout().focal);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame, camera %p, eye (%.1f %.1f %.1f), pitch %.2f yaw %.2f roll %.2f, focal %.1f (%.2f degrees high)",
                  reinterpret_cast<void*>(camera), e[0], e[1], e[2], a[0], a[1], a[2], focal, FovYDeg(focal));
    }
    g->applier->Compute(camera, location, rotation, FovYDeg(focal), HeldAndNoted, g->lean);
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    const Angles drawn = Turned(CleanAngles(), cleanRotation, rotation);
    g->drawnEye = FromSharedPoint(location);
    g->drawnAngles[0] = static_cast<float>(drawn.a);
    g->drawnAngles[1] = static_cast<float>(drawn.b);
    g->drawnAngles[2] = g->rolls ? static_cast<float>(g->cleanAngles[2] + Unwrap(rotation.roll - cleanRotation.roll)) : g->cleanAngles[2];
    float* we = Eye(camera);
    we[0] = static_cast<float>(g->drawnEye.x);
    we[1] = static_cast<float>(g->drawnEye.y);
    we[2] = static_cast<float>(g->drawnEye.z);
    float* wa = AngleFloats(camera);
    wa[0] = g->drawnAngles[0];
    wa[1] = g->drawnAngles[1];
    wa[2] = g->drawnAngles[2];
    g->posed = true;
    PlaceAim();
}

// The clean view back. The game's earthquake shake (applied right after
// the render makes the camera active) adds a few units and
// degrees to the active camera's eye and all three angles, and that is kept
// on the clean view, as the game would have left it. A larger change is the game
// putting the camera somewhere outright (a teleport or a load run by a
// script), which is left as the game wrote it.
void Restore() {
    float* e = Eye(g->camera);
    float* a = AngleFloats(g->camera);
    const float drawnEye[3] = {static_cast<float>(g->drawnEye.x), static_cast<float>(g->drawnEye.y), static_cast<float>(g->drawnEye.z)};
    const float cleanEye[3] = {static_cast<float>(g->cleanEye.x), static_cast<float>(g->cleanEye.y), static_cast<float>(g->cleanEye.z)};
    bool shaken = true;
    for (int i = 0; i < 3; ++i) shaken = shaken && std::fabs(e[i] - drawnEye[i]) < kShake;
    for (int i = 0; i < 3; ++i) shaken = shaken && std::fabs(Unwrap(a[i] - g->drawnAngles[i])) < kShake;
    if (!shaken) {
        if (!g->loggedMoved) log::Line("view: the game moved the camera during a frame, so it keeps where the game put it");
        g->loggedMoved = true;
        return;
    }
    for (int i = 0; i < 3; ++i) e[i] = cleanEye[i] + (e[i] - drawnEye[i]);
    for (int i = 0; i < 2; ++i) a[i] = static_cast<float>(Wrap360(g->cleanAngles[i] + Unwrap(a[i] - g->drawnAngles[i])));
    a[2] = g->cleanAngles[2] + (a[2] - g->drawnAngles[2]);
}

// Whether what is projected now is the posed camera's view with a roll, and
// that roll ready to put on it.
bool Rolling() {
    if (!g->posed || !g->inRender || At<std::uintptr_t>(F().core.activeCamera) != g->camera) return false;
    const float deg = AngleFloats(g->camera)[2];
    if (deg == 0) return false;
    if (deg != g->rollDeg) {
        g->rollDeg = deg;
        g->roll = ScreenRoll(deg);
    }
    return true;
}

void TurnOnScreen(float* xy) {
    const float* centre = &At<float>(g->camera + F().roll.value->projectedCentre);
    g->roll.TurnAbout(xy[0], xy[1], centre[0], centre[1]);
}

template <int N>
void __cdecl Project(void* in, float* out) {
    g_project[N](in, out);
    if (!Rolling()) return;
    TurnOnScreen(out);
    ++g->rolledPoints;
}

void __cdecl RollPortal(std::uintptr_t poly) {
    if (!Rolling()) return;
    const found::Roll& roll = *F().roll.value;
    const int corners = (At<std::uint32_t>(poly + roll.portalType) & roll.portalQuad) ? 4 : 3;
    for (int i = 0; i < corners; ++i) TurnOnScreen(&At<float>(poly + roll.portalCorners + i * roll.portalCornerSize));
    ++g->rolledPortals;
}

void __cdecl RollVertex(std::uintptr_t vertex) {
    if (!Rolling()) return;
    TurnOnScreen(&At<float>(vertex));
    float* view = &At<float>(vertex + F().roll.value->vertexView);
    g->roll.Turn(view[0], view[1]);
    ++g->rolledVertices;
}

long __cdecl ViewMatrix(float* m, const void* eye, const void* at, const void* up) {
    const long hr = g_viewMatrix(m, eye, at, up);
    if (hr >= 0 && reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == F().roll.value->viewReturnsTo && Rolling()) {
        g->roll.TurnView(m);
        ++g->rolledViews;
    }
    return hr;
}

// The portal and object sites are inside the engine's SSE projection loops,
// so the flags, every register and the whole x87 and SSE state are kept
// round the call (EBX keeps the stack as it was), and the instructions MinHook
// moved are run after it.
#define UHT_ARX_ROLL_SITE(name, address, helper, original) \
    __declspec(naked) void name() {                        \
        __asm pushfd                                       \
        __asm pushad                                       \
        __asm lea eax, address                             \
        __asm mov ebx, esp                                 \
        __asm sub esp, 528                                 \
        __asm and esp, -16                                 \
        __asm fxsave [esp]                                 \
        __asm sub esp, 16                                  \
        __asm mov [esp], eax                               \
        __asm call helper                                  \
        __asm add esp, 16                                  \
        __asm fxrstor [esp]                                \
        __asm mov esp, ebx                                 \
        __asm popad                                        \
        __asm popfd                                        \
        __asm jmp dword ptr [original]                     \
    }

UHT_ARX_ROLL_SITE(PortalSite0, [esi], RollPortal, g_portal)
UHT_ARX_ROLL_SITE(PortalSite1, [esi], RollPortal, g_portal + 4)
UHT_ARX_ROLL_SITE(PortalSite2, [esi], RollPortal, g_portal + 8)
UHT_ARX_ROLL_SITE(PortalSite3, [esi], RollPortal, g_portal + 12)
UHT_ARX_ROLL_SITE(ObjectSite, [esi + ecx], RollVertex, g_object)

#undef UHT_ARX_ROLL_SITE

void (*const kPortalSites[found::kMostRollSites])() = {&PortalSite0, &PortalSite1, &PortalSite2, &PortalSite3};
void(__cdecl* const kProjects[found::kMostRollSites])(void*, float*) = {&Project<0>, &Project<1>, &Project<2>, &Project<3>};

std::uintptr_t __fastcall Render(void* self, void* edx) {
    g->inRender = true;
    g->computed = false;
    g->posed = false;
    const std::uintptr_t r = g_render(self, edx);
    g->inRender = false;
    if (g->rolls && !g->loggedRoll && (g->rolledPoints || g->rolledPortals || g->rolledVertices || g->rolledViews)) {
        g->loggedRoll = true;
        log::Line("view: the first frame drawn with a roll (%.1f degrees) turned %u projected points, %u portals, %u object vertices "
                  "and %u frustum views",
                  g->rollDeg, g->rolledPoints, g->rolledPortals, g->rolledVertices, g->rolledViews);
    }
    g->rolledPoints = g->rolledPortals = g->rolledVertices = g->rolledViews = 0;
    if (g->posed) Restore();
    // The pick at the start of the next frame reads where things were drawn
    // in this one; with nothing posed, the screen's centre is right for it.
    else g->shown = AimShown::NotPosed;
    return r;
}

std::uintptr_t __cdecl Activate(void* camera) {
    if (g->inRender && !g->computed && reinterpret_cast<std::uintptr_t>(camera) == F().core.camera) {
        g->computed = true;
        g->camera = F().core.camera;
        Pose();
    }
    return g_activate(camera);
}

// The crosshair, drawn round the screen's centre, is drawn round where the
// clean aim shows on the drawn screen instead. With the aim off the drawn
// screen it is not drawn.
std::uintptr_t __cdecl DrawBitmap(void* device, float x, float y, float w, float h, float z, void* texture, std::uint32_t colour) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != F().crosshair.value->returnsTo || !g->posed)
        return g_drawBitmap(device, x, y, w, h, z, texture, colour);
    if (g->shown != AimShown::On) {
        if (!g->loggedHidden) {
            g->loggedHidden = true;
            log::Line("view: the clean aim is off the drawn screen, so the crosshair is not drawn");
        }
        return 0;
    }
    const float nx = static_cast<float>(g->aimX - w * 0.5), ny = static_cast<float>(g->aimY - h * 0.5);
    if (!g->loggedCrosshair) {
        g->loggedCrosshair = true;
        log::Line("view: the crosshair is drawn at (%.1f, %.1f), off the centre's (%.1f, %.1f), on the clean aim", nx, ny, x, y);
    }
    return g_drawBitmap(device, nx, ny, w, h, z, texture, colour);
}

// The mouse look pick asks about the point of the last drawn frame where the
// clean aim showed: the pick reads the screen positions that render gave each
// object. With the aim off that screen it asks about a point far off it, and
// nothing is picked.
std::uintptr_t __cdecl PickAt(void* point, long flag) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != F().pick.value->returnsTo || g->shown == AimShown::NotPosed)
        return g_pickAt(point, flag);
    const Point2 centre = *static_cast<const Point2*>(point);
    Point2 moved{static_cast<std::int16_t>(-8 * centre.x), static_cast<std::int16_t>(-8 * centre.y)};
    if (g->shown == AimShown::On) {
        moved.x = static_cast<std::int16_t>(std::lround(std::fmax(-kPickReach, std::fmin(kPickReach, g->aimX))));
        moved.y = static_cast<std::int16_t>(std::lround(std::fmax(-kPickReach, std::fmin(kPickReach, g->aimY))));
    }
    if (!g->loggedPick) {
        g->loggedPick = true;
        log::Line("view: the mouse look pick looks at (%d, %d) on the drawn screen, off its (%d, %d)", moved.x, moved.y, centre.x, centre.y);
    }
    return g_pickAt(&moved, flag);
}

// Why the mouse look pick is not moved onto the clean aim: its call, or the
// line walk the aim is traced with, was not found. "" when it is.
std::string PickOff() {
    if (!F().pick.value) return F().pick.why;
    if (!F().level.value) return "the level the aim is traced through was not found: " + F().level.why;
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
    hooks::CreateHookOrThrow(target, detour, &original, what);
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
    if (!F().level.value) return "the level the aim is traced through was not found: " + F().level.why;
    return {};
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    g->placesAim = PickOff().empty() || CrosshairOff().empty();
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    hooks::InitializeHooksOrThrow();
    Hook(F().core.activate, reinterpret_cast<void*>(&Activate), g_activate, "the active camera's setter");
    Hook(F().core.render, reinterpret_cast<void*>(&Render), g_render, "the frame's render");
    if (const std::string why = CrosshairOff(); why.empty())
        Hook(F().crosshair.value->drawBitmap, reinterpret_cast<void*>(&DrawBitmap), g_drawBitmap, "the bitmap draw");
    else if (profile.crosshair.rfind("backend:", 0) == 0) uht::hold::Missing("crosshair", why);
    if (const std::string why = PickOff(); why.empty())
        Hook(F().pick.value->pickAt, reinterpret_cast<void*>(&PickAt), g_pickAt, "the object pick");
    else log::Line("view: the mouse look pick takes what is drawn at the screen's centre, not on the clean aim: %s", why.c_str());
    if (const auto& roll = F().roll.value) {
        for (std::size_t i = 0; i < roll->projections.size(); ++i)
            Hook(roll->projections[i], reinterpret_cast<void*>(kProjects[i]), g_project[i], "a projection with no roll");
        for (std::size_t i = 0; i < roll->portals.size(); ++i)
            Hook(roll->portals[i], reinterpret_cast<void*>(kPortalSites[i]), g_portal[i], "the portal test's projected corners");
        Hook(roll->object, reinterpret_cast<void*>(&ObjectSite), g_object, "the object draw's projected vertex");
        Hook(roll->viewMatrix, reinterpret_cast<void*>(&ViewMatrix), g_viewMatrix, "the view matrix build");
        g->rolls = true;
    } else {
        log::Line("view: the head's roll is not drawn: %s", F().roll.why.c_str());
    }
    EnableHooks();
}

}  // namespace uht::arx::view
