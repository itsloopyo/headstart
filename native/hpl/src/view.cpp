// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "discover.h"
#include "follow.h"
#include "game.h"
#include "pose_applier.h"

namespace uht::hpl::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace frame = ::uht::hpl3;
using game::CameraPose;
using Gate = uht::profile::BasicGate<profile::Path>;

// The crosshair's aim is traced this far down the clean view; a trace that
// meets nothing puts the aim at infinity along it.
constexpr double kAimReachMetres = 100.0;
// The lean is held this far off a wall along its normal; a lean at a glancing
// angle needs further to come within it, and the reach grows to see it.
// After amnesia-rebirth-headtracking src/lean_trace.cpp, as the HPL3 backend.
constexpr double kMinApproachCos = 0.25;

// cScene::Render(float frameTime, flags), cLuxPlayer::DrawHud(float frameTime)
// and cGuiSet::DrawGfx(gfx, pos, size, colour, material, rotation, custom
// pivot, pivot), all thiscall, as amnesia-the-dark-descent-headtracking
// src/crosshair_hook.cpp:42-47 calls the last two.
struct Vec3f {
    float x, y, z;
};
using RenderFn = std::uintptr_t(__fastcall*)(void* scene, void* edx, float frameTime, unsigned flags);
using DrawHudFn = std::uintptr_t(__fastcall*)(void* player, void* edx, float frameTime);
using DrawGfxFn = std::uintptr_t(__fastcall*)(void* set, void* edx, void* gfx, const Vec3f* pos, const void* size, const void* colour,
                                              int material, float rotation, int customPivot, const void* pivot);

// HPL1: cScene::UpdateRenderList(float frameTime), cScene::Render(updater,
// float frameTime), cPlayer::OnDraw() and cGraphicsDrawer's
// DrawGfxObject(gfx, pos) and DrawGfxObject(gfx, pos, size, colour, flip h,
// flip v, angle), all thiscall and returning nothing; discovery checks what each pops
// (native/hpl/src/discover1.cpp).
using CullFn = void(__fastcall*)(void* scene, void* edx, float frameTime);
using Render1Fn = void(__fastcall*)(void* scene, void* edx, void* updater, float frameTime);
using OnDrawFn = void(__fastcall*)(void* player, void* edx);
using DrawFn = void(__fastcall*)(void* drawer, void* edx, void* gfx, const Vec3f* pos);
using DrawSizedFn = void(__fastcall*)(void* drawer, void* edx, void* gfx, const Vec3f* pos, const void* size, const void* colour, bool flipH, bool flipV,
                                      float angle);

RenderFn g_render = nullptr;
DrawHudFn g_drawHud = nullptr;
DrawGfxFn g_drawGfx = nullptr;
CullFn g_cull = nullptr;
Render1Fn g_render1 = nullptr;
OnDrawFn g_onDraw = nullptr;
DrawFn g_draw = nullptr;
DrawSizedFn g_drawSized = nullptr;

struct ResolvedGate {
    Gate gate;
    found::ScriptFunction function;
};

// One frame's view: computed once, by whichever of the HUD's draw (which the
// engine's main loop sends before the scene's render) and the render comes
// first, and used by both; in HPL1, by the first of the scene's cull, the
// player's draw and the render.
struct Frame {
    std::uintptr_t camera = 0;
    game::Camera clean;
    CameraPose drawn;
    bool posed = false;
    bool aimOnScreen = false;
    double aimX = 0, aimY = 0;  // where the clean aim shows, -1 to 1, x right and y up
    // HPL1: how far the crosshair moves from the cursor, in the GUI's virtual screen.
    float shift[2] = {0, 0};
};

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    double leanMargin = 0;  // metres
    std::vector<ResolvedGate> gates;
    bool crosshair = false;
    // Renders so far, and the render whose view `frame` holds.
    std::uint64_t renders = 0;
    std::uint64_t framed = ~0ull;
    Frame frame;
    bool inDrawHud = false;
    bool inOnDraw = false;
    // The gfx DrawHud last drew the crosshair with; the use-item state draws
    // flashes of the same gfx before it.
    void* crosshairGfx = nullptr;
    std::string lastHeld = "-";
    std::string lastTraceFailure;
    std::string lastLeanFailure;
    bool loggedFirst = false;
    bool loggedCrosshair = false;
    bool loggedHudSize = false;
};
State* g = nullptr;

const found::Found& F() { return found::Get(); }

void NoteFailure(std::string& last, const std::string& why, const char* what) {
    if (why == last) return;
    if (!why.empty()) log::Line("view: %s: %s", what, why.c_str());
    else log::Line("view: %s is traced again", what);
    last = why;
}

cameraunlock::camera::LeanObstruction LeanQuery(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                                float maxDistance) {
    double s[3], d[3];
    frame::FromShared({start.x, start.y, start.z}, s);
    frame::FromShared({direction.x * uht::kCmPerMetre, direction.y * uht::kCmPerMetre, direction.z * uht::kCmPerMetre}, d);
    const double margin = g->leanMargin;
    const double reach = maxDistance / uht::kCmPerMetre + margin * (1.0 / kMinApproachCos - 1.0);
    cameraunlock::camera::LeanObstruction out;
    out.queried = true;
    const game::Trace t = game::ClosestBody(s, d, reach);
    if (t.result == game::Trace::Result::Failed) {
        // A trace that could not be made holds the lean at the eye.
        NoteFailure(g->lastLeanFailure, t.why, "the lean is held at the eye, its trace failed");
        out.blocked = true;
        out.distance = 0;
        return out;
    }
    NoteFailure(g->lastLeanFailure, {}, "the lean");
    if (t.result == game::Trace::Result::Miss) return out;
    double cosine = std::fabs(d[0] * t.normal[0] + d[1] * t.normal[1] + d[2] * t.normal[2]);
    if (!(cosine > kMinApproachCos)) cosine = kMinApproachCos;
    out.blocked = true;
    out.distance = static_cast<float>(std::fmax(0.0, t.distance - margin / cosine) * uht::kCmPerMetre);
    return out;
}

std::string GateHolds() {
    for (const ResolvedGate& r : g->gates) {
        const double v = game::Call(r.function);
        bool block = false;
        switch (r.gate.kind) {
            case Gate::Kind::WhileTrue: block = v != 0; break;
            case Gate::Kind::WhileFalse: block = v == 0; break;
            case Gate::Kind::WhileEquals: block = v == r.gate.value; break;
            case Gate::Kind::UnlessEquals: block = v != r.gate.value; break;
            case Gate::Kind::WhileAbove: block = v > r.gate.value; break;
            case Gate::Kind::WhileBelow: block = v < r.gate.value; break;
            case Gate::Kind::Class:
            case Gate::Kind::ViewNear: break;  // refused by profile::Parse
        }
        if (block && !uht::profile::CutsceneLifted(r.gate)) return r.gate.reason;
    }
    return {};
}

std::string HeldBy() {
    std::string held = game::EngineHolds(config::CutscenesTracked());
    if (held.empty()) held = GateHolds();
    if (held != g->lastHeld) {
        log::Line("view: %s", held.empty() ? "the head pose goes on" : ("the head pose is held off: " + held).c_str());
        g->lastHeld = held;
    }
    return held;
}

// HPL1's aim: the clean camera's ray through the player's cursor, which is
// the ray the game picks along (Penumbra's cPlayer unprojects its cursor
// through the camera), in the GUI's virtual screen of twice the cursor's rest.
bool CursorRay(Frame& f, double out[3], float cursor[2]) {
    const found::Cursor& x = *F().cursor.value;
    if (!game::ReadCursor(cursor)) return false;
    const double t = std::tan(f.clean.fov / 2);
    const double v[3] = {(cursor[0] / x.centre[0] - 1) * t * f.clean.aspect, (1 - cursor[1] / x.centre[1]) * t, -1};
    const frame::Rot3 r = frame::Compose(f.clean.pose.yaw, f.clean.pose.pitch, f.clean.pose.roll);
    double n = 0;
    for (int i = 0; i < 3; ++i) {
        out[i] = r.m[i * 3] * v[0] + r.m[i * 3 + 1] * v[1] + r.m[i * 3 + 2] * v[2];
        n += out[i] * out[i];
    }
    for (int i = 0; i < 3; ++i) out[i] /= std::sqrt(n);
    return true;
}

// Where the clean aim shows in the drawn picture: down the clean view (HPL1:
// through the cursor) to the first body, or at infinity along it. The game's
// own focus ray (cLuxMapHelper::GetClosestEntity) is not the one traced, so
// the depth a lean sees the aim at can differ from what the game focuses on.
void PlaceAim(Frame& f) {
    const bool hpl1 = F().core.generation == found::Generation::Hpl1;
    double forward[3];
    float cursor[2] = {0, 0};
    if (!hpl1) {
        frame::Forward(f.clean.pose.yaw, f.clean.pose.pitch, forward);
    } else if (!CursorRay(f, forward, cursor)) {
        NoteFailure(g->lastTraceFailure, "the player's cursor cannot be read", "the crosshair is not drawn");
        f.aimOnScreen = false;
        return;
    }
    const game::Trace t = game::ClosestBody(f.clean.pose.pos, forward, kAimReachMetres);
    if (t.result == game::Trace::Result::Failed) {
        NoteFailure(g->lastTraceFailure, t.why, "the crosshair is not drawn, its aim's trace failed");
        f.aimOnScreen = false;
        return;
    }
    NoteFailure(g->lastTraceFailure, {}, "the crosshair's aim");
    double target[3];
    for (int i = 0; i < 3; ++i)
        target[i] = t.result == game::Trace::Result::Hit ? f.clean.pose.pos[i] + forward[i] * t.distance : f.drawn.pos[i] + forward[i];
    f.aimOnScreen = frame::Project(f.drawn, target, f.clean.fov, f.clean.aspect, f.aimX, f.aimY);
    if (hpl1 && f.aimOnScreen) {
        const found::Cursor& x = *F().cursor.value;
        f.shift[0] = static_cast<float>((f.aimX + 1) * x.centre[0] - cursor[0]);
        f.shift[1] = static_cast<float>((1 - f.aimY) * x.centre[1] - cursor[1]);
    }
}

void LogFirst(const Frame& f) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    log::Line("view: first posed frame, camera %p at (%.2f %.2f %.2f), pitch %.3f yaw %.3f roll %.3f rad, FOV %.3f rad, aspect %.3f, near clip %.3f m",
              reinterpret_cast<void*>(f.camera), f.clean.pose.pos[0], f.clean.pose.pos[1], f.clean.pose.pos[2], f.clean.pose.pitch,
              f.clean.pose.yaw, f.clean.pose.roll, f.clean.fov, f.clean.aspect, f.clean.nearClip);
}

// This render's view, computed on the first call for it.
const Frame& ThisFrame() {
    if (g->framed == g->renders) return g->frame;
    g->framed = g->renders;
    Frame& f = g->frame;
    f = Frame{};
    f.camera = game::PlayerCamera();
    if (!f.camera) return f;
    f.clean = game::ReadCamera(f.camera);
    Vec3 location = frame::ToShared(f.clean.pose.pos);
    Rot rotation = frame::ToShared(f.clean.pose);
    const bool euler = f.clean.euler;
    const auto heldBy = [euler]() -> std::string {
        if (!euler) return "the camera is turned by a matrix, not its angles";
        return HeldBy();
    };
    g->applier->Compute(f.camera, location, rotation, f.clean.fov / frame::kDeg, heldBy, g->lean);
    f.drawn = f.clean.pose;
    frame::FromShared(location, f.drawn.pos);
    frame::FromShared(rotation, f.drawn);
    f.posed = !game::SameOnCamera(f.drawn, f.clean.pose);
    if (!f.posed) return f;
    LogFirst(f);
    if (g->crosshair) PlaceAim(f);
    return f;
}

// Whether the frame's pose may go on the camera: it is posed, and the camera
// it was worked out for is still the player's. The camera may have gone
// between the HUD's draw and the render only by the game freeing it, and then
// there is none to pose.
bool Poses(const Frame& f) { return f.posed && game::PlayerCamera() == f.camera; }

// The drawn pose onto the camera and the held models, for one cull or draw.
void PoseOn(const Frame& f) {
    game::WritePose(f.camera, f.drawn);
    follow::Apply(f.clean.pose, f.drawn);
}

void PoseOff(const Frame& f) {
    follow::Restore();
    game::Restore(f.camera, f.drawn, f.clean.pose);
}

std::uintptr_t __fastcall Render(void* scene, void* edx, float frameTime, unsigned flags) {
    const Frame& f = ThisFrame();
    ++g->renders;
    if (!Poses(f)) return g_render(scene, edx, frameTime, flags);
    PoseOn(f);
    const std::uintptr_t r = g_render(scene, edx, frameTime, flags);
    PoseOff(f);
    return r;
}

std::uintptr_t __fastcall DrawHud(void* player, void* edx, float frameTime) {
    g->inDrawHud = true;
    const std::uintptr_t r = g_drawHud(player, edx, frameTime);
    g->inDrawHud = false;
    return r;
}

// The crosshair DrawHud draws round the HUD's centre, and the use-item flashes
// of it, are drawn round where the clean aim shows instead. Other draws on the
// set in DrawHud (its focus text, one DrawGfx a glyph through DrawFont) stay.
std::uintptr_t __fastcall DrawGfx(void* set, void* edx, void* gfx, const Vec3f* pos, const void* size, const void* colour, int material,
                                  float rotation, int customPivot, const void* pivot) {
    const auto original = [&](const Vec3f* at) { return g_drawGfx(set, edx, gfx, at, size, colour, material, rotation, customPivot, pivot); };
    const found::Crosshair& x = *F().crosshair.value;
    if (!g->inDrawHud || !pos || reinterpret_cast<std::uintptr_t>(set) != game::ReadBasePointer(x.hudSet)) return original(pos);
    const bool own = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == x.drawnFrom;
    if (own) g->crosshairGfx = gfx;
    if (!own && gfx != g->crosshairGfx) return original(pos);
    const Frame& f = ThisFrame();
    if (!f.posed) return original(pos);
    if (!f.aimOnScreen) return 0;
    float span[2];
    if (!game::ReadBaseFloats(x.virtualSize, span) || !(span[0] > 0) || !(span[1] > 0)) {
        if (!g->loggedHudSize) log::Line("view: the HUD set's virtual size cannot be read, so the crosshair stays at the centre");
        g->loggedHudSize = true;
        return original(pos);
    }
    // The set spans its virtual size across the whole screen; GUI y runs down.
    const Vec3f moved{static_cast<float>(pos->x + f.aimX * span[0] / 2), static_cast<float>(pos->y - f.aimY * span[1] / 2), pos->z};
    if (!g->loggedCrosshair) {
        g->loggedCrosshair = true;
        log::Line("view: the crosshair is drawn at (%.1f, %.1f) on the HUD, off (%.1f, %.1f), where the clean aim shows", moved.x, moved.y, pos->x,
                  pos->y);
    }
    return original(&moved);
}

// HPL1: the scene culls with the camera's frustum before the player's draw
// and the render, after each logic update, so the pose is on for both.
void __fastcall Cull(void* scene, void* edx, float frameTime) {
    game::SetScene(reinterpret_cast<std::uintptr_t>(scene));
    const Frame& f = ThisFrame();
    if (!Poses(f)) return g_cull(scene, edx, frameTime);
    PoseOn(f);
    g_cull(scene, edx, frameTime);
    PoseOff(f);
}

void __fastcall Render1(void* scene, void* edx, void* updater, float frameTime) {
    game::SetScene(reinterpret_cast<std::uintptr_t>(scene));
    const Frame& f = ThisFrame();
    ++g->renders;
    if (!Poses(f)) return g_render1(scene, edx, updater, frameTime);
    PoseOn(f);
    g_render1(scene, edx, updater, frameTime);
    PoseOff(f);
}

void __fastcall OnDraw(void* player, void* edx) {
    g->inOnDraw = true;
    g_onDraw(player, edx);
    g->inOnDraw = false;
}

// How a draw through the gfx drawer goes on.
enum class CrosshairDrawn {
    AsIs,    // not one of the crosshair's, or the pose is off
    Moved,   // at the cursor moved to where the clean aim shows
    Hidden,  // the aim is off screen
};

// The crosshair the player's OnDraw draws round its cursor, at the cursor
// moved to where the clean aim shows (into `moved`).
CrosshairDrawn CrosshairDraw(std::uintptr_t from, const Vec3f* pos, Vec3f& moved) {
    const found::Cursor& x = *F().cursor.value;
    if (!g->inOnDraw || !pos || std::find(x.drawnFrom.begin(), x.drawnFrom.end(), from) == x.drawnFrom.end()) return CrosshairDrawn::AsIs;
    const Frame& f = ThisFrame();
    if (!f.posed) return CrosshairDrawn::AsIs;
    if (!f.aimOnScreen) return CrosshairDrawn::Hidden;
    moved = Vec3f{pos->x + f.shift[0], pos->y + f.shift[1], pos->z};
    if (!g->loggedCrosshair) {
        g->loggedCrosshair = true;
        log::Line("view: the crosshair is drawn at (%.1f, %.1f), off (%.1f, %.1f), where the clean aim shows", moved.x, moved.y, pos->x, pos->y);
    }
    return CrosshairDrawn::Moved;
}

void __fastcall Draw(void* drawer, void* edx, void* gfx, const Vec3f* pos) {
    Vec3f moved{};
    switch (CrosshairDraw(reinterpret_cast<std::uintptr_t>(_ReturnAddress()), pos, moved)) {
        case CrosshairDrawn::Hidden: return;
        case CrosshairDrawn::Moved: return g_draw(drawer, edx, gfx, &moved);
        case CrosshairDrawn::AsIs: return g_draw(drawer, edx, gfx, pos);
    }
}

void __fastcall DrawSized(void* drawer, void* edx, void* gfx, const Vec3f* pos, const void* size, const void* colour, bool flipH, bool flipV,
                          float angle) {
    Vec3f moved{};
    switch (CrosshairDraw(reinterpret_cast<std::uintptr_t>(_ReturnAddress()), pos, moved)) {
        case CrosshairDrawn::Hidden: return;
        case CrosshairDrawn::Moved: return g_drawSized(drawer, edx, gfx, &moved, size, colour, flipH, flipV, angle);
        case CrosshairDrawn::AsIs: return g_drawSized(drawer, edx, gfx, pos, size, colour, flipH, flipV, angle);
    }
}

struct Planned {
    std::uintptr_t target;
    void* detour;
    void** original;
    const char* what;
};

// All or none: the crosshair detours read the frame Render works out, so they
// never run without it, and a hook that fails takes the others back out.
void HookAll(const std::vector<Planned>& plan) {
    auto& hm = hooks::HookManager::Instance();
    std::vector<void*> made;
    try {
        for (const Planned& p : plan) {
            cameraunlock::hooks::CreateHookOrThrow(p.target, p.detour, p.original, p.what);
            made.push_back(reinterpret_cast<void*>(p.target));
        }
        for (const Planned& p : plan)
            cameraunlock::hooks::EnableHookOrThrow(p.target, p.what);
    } catch (...) {
        for (void* t : made) hm.RemoveHook(t);
        throw;
    }
    for (const Planned& p : plan) log::Line("view: hooked %s at %p", p.what, reinterpret_cast<void*>(p.target));
}

}  // namespace

std::string CrosshairOff() {
    if (F().core.generation == found::Generation::Hpl1) {
        if (!F().cursor.value) return F().cursor.why;
    } else if (!F().crosshair.value) {
        return F().crosshair.why;
    }
    if (!F().physics.value) return "the physics world the aim is traced through was not found: " + F().physics.why;
    return {};
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile) {
    g = new State();
    for (const Gate& gate : profile.gates) {
        const auto it = F().scripts.find(gate.path.function);
        if (it == F().scripts.end())
            throw std::runtime_error("the profile's gate \"" + gate.reason + "\" reads " + gate.path.function +
                                     ", which the game registers no script function as");
        const found::ScriptFunction& fn = it->second;
        if (fn.returns == 'v' || fn.returns == 's')
            throw std::runtime_error("the profile's gate \"" + gate.reason + "\" reads " + fn.declaration + ", which returns no number");
        if (fn.declaration.find("()") == std::string::npos || !fn.popsNothing)
            throw std::runtime_error("the profile's gate \"" + gate.reason + "\" reads " + fn.declaration + ", which takes arguments");
        g->gates.push_back({gate, fn});
        log::Line("gate: %s while %s", gate.reason.c_str(), fn.declaration.c_str());
    }
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    if (profile.collision.enabled && F().physics.value) {
        g->lean.query = &LeanQuery;
        g->leanMargin = profile.collision.radiusCm / uht::kCmPerMetre;
        log::Line("lean: kept %.0f cm off the physics world's bodies", profile.collision.radiusCm);
    }
    g->crosshair = CrosshairOff().empty();
    follow::Install(profile.follows, profile.carried);
    cameraunlock::hooks::InitializeHooksOrThrow();
    std::vector<Planned> plan;
    if (F().core.generation == found::Generation::Hpl1) {
        plan.push_back({F().core.updateRenderList, reinterpret_cast<void*>(&Cull), reinterpret_cast<void**>(&g_cull), "cScene::UpdateRenderList"});
        plan.push_back({F().core.render, reinterpret_cast<void*>(&Render1), reinterpret_cast<void**>(&g_render1), "cScene::Render"});
        if (g->crosshair) {
            const found::Cursor& x = *F().cursor.value;
            plan.push_back({x.onDraw, reinterpret_cast<void*>(&OnDraw), reinterpret_cast<void**>(&g_onDraw), "cPlayer::OnDraw"});
            plan.push_back({x.draw, reinterpret_cast<void*>(&Draw), reinterpret_cast<void**>(&g_draw), "cGraphicsDrawer::DrawGfxObject"});
            plan.push_back({x.drawSized, reinterpret_cast<void*>(&DrawSized), reinterpret_cast<void**>(&g_drawSized),
                            "cGraphicsDrawer::DrawGfxObject (sized)"});
        }
    } else {
        plan.push_back({F().core.render, reinterpret_cast<void*>(&Render), reinterpret_cast<void**>(&g_render), "cScene::Render"});
        if (g->crosshair) {
            plan.push_back({F().crosshair.value->drawHud, reinterpret_cast<void*>(&DrawHud), reinterpret_cast<void**>(&g_drawHud), "cLuxPlayer::DrawHud"});
            plan.push_back({F().crosshair.value->drawGfx, reinterpret_cast<void*>(&DrawGfx), reinterpret_cast<void**>(&g_drawGfx), "cGuiSet::DrawGfx"});
        }
    }
    HookAll(plan);
}

}  // namespace uht::hpl::view
