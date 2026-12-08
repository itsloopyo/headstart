// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "carried.h"
#include "flash_movie.h"
#include "frame.h"
#include "reticle.h"

namespace uht::lithtech::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace cam = ::cameraunlock::camera;

// Virtual members: `this` in ECX, the arguments on the stack. A __fastcall
// detour takes `this` from ECX and the unused EDX rides along.
using RenderCameraFn = std::int32_t(__fastcall*)(void* self, void* edx, lt::Object camera, const char* technique);
using WorldPosToScreenPosFn = std::int32_t(__fastcall*)(void* self, void* edx, lt::Object camera, const lt::Vector* world,
                                                         lt::Vector* screen);
// F.E.A.R. 2: a scene set up from a view the game code hands over, five stack
// arguments (lt.h, fear2::renderer_slot::SceneView).
using SceneViewFn = bool(__fastcall*)(void* self, void* edx, lt::RigidTransform* view, lt::fear2::Camera* camera, void* a3, float f4,
                                      float f5);
RenderCameraFn g_render = nullptr;
SceneViewFn g_sceneView = nullptr;
// F.E.A.R. 2: the scene again and the view models (lt.h, fear2::renderer_slot::SceneAgain).
using SceneAgainFn = bool(__fastcall*)(void* self, void* edx, lt::RigidTransform* view, lt::fear2::Camera* camera, void* models,
                                       lt::fear2::Camera* modelCamera, void* a5, float f6, float f7);
SceneAgainFn g_sceneAgain = nullptr;
// F.E.A.R. 2: the render of the scene set up (lt.h, fear2::renderer_slot::RenderScene).
using RenderSceneFn = bool(__fastcall*)(void* self, void* edx);
RenderSceneFn g_renderScene = nullptr;
// Set on the thread inside SceneAgain, whose scene keeps the game's view.
thread_local bool t_sceneAgain = false;
// Set on the thread inside a draw the pose is on, so the calls it makes are left alone.
thread_local bool t_drawing = false;
WorldPosToScreenPosFn g_project = nullptr;

using Gate = profile::BasicGate<Path>;

struct State {
    Engine* engine = nullptr;
    Module exe;
    Profile profile;
    std::optional<uht::view::PoseApplier> applier;
    cam::LineSweep sweep;
    bool connected = false;
    bool failed = false;
    // The camera the player's view was last drawn from, and the transform it was
    // drawn with, for the HUD's projections after the draw.
    lt::Object playerCamera = nullptr;
    bool live = false;
    lt::RigidTransform drawn{};
    std::chrono::steady_clock::time_point awayLogged{};
    std::int32_t gameMode = -1;  // the last one logged
    double fovDeg = 0;  // the vertical FOV of the view being computed, for view.zoomed
};
State g;

std::optional<double> ReadValue(const Path& p) {
    if (p.root == Path::Root::Flash) return flash::Value(p.name);
    if (p.root == Path::Root::Engine) {
        std::int32_t mode = 0;
        if (!g.engine->GameMode(mode)) return std::nullopt;
        if (mode != g.gameMode) {
            log::Line("view: the engine's game mode is %d (no game: %d)", mode, g.engine->Fear().gameModeNone);
            g.gameMode = mode;
        }
        return mode;
    }
    if (p.root == Path::Root::View) {
        const std::optional<bool> zoomed = Zoomed(g.fovDeg, g.applier->ZoomBase());
        if (!zoomed) return std::nullopt;
        return *zoomed ? 1.0 : 0.0;
    }
    float v = 0;
    if (!g.engine->ConsoleFloat(p.name.c_str(), v)) return std::nullopt;
    return v;
}

bool AllTruthy(const std::vector<Path>& paths) {
    for (const Path& p : paths) {
        const auto v = ReadValue(p);
        if (!v || *v == 0) return false;
    }
    return true;
}

bool AnyTruthy(const std::vector<Path>& paths) {
    for (const Path& p : paths)
        if (const auto v = ReadValue(p); v && *v != 0) return true;
    return false;
}

// Empty when the gate lets the pose through, otherwise why not.
std::string GateHolds(const Gate& gate) {
    if (!gate.unless.empty() && AllTruthy(gate.unless)) return {};
    if (AnyTruthy(gate.unlessAny)) return {};
    const std::optional<double> v = ReadValue(gate.path);
    if (!v) return gate.unreadable == Gate::Unreadable::Block ? gate.reason + " (the engine has no " + gate.path.text + ")" : std::string{};
    bool block = false;
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: block = *v != 0; break;
        case Gate::Kind::WhileFalse: block = *v == 0; break;
        case Gate::Kind::WhileEquals: block = *v == gate.value; break;
        case Gate::Kind::UnlessEquals: block = *v != gate.value; break;
        case Gate::Kind::WhileAbove: block = *v > gate.value; break;
        case Gate::Kind::WhileBelow: block = *v < gate.value; break;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;  // refused by Parse
    }
    return block && !::uht::profile::CutsceneLifted(gate) ? gate.reason : std::string{};
}

// Whether `eye` is the player's own: within reach of the client object, where a
// first-person camera rides. A cutscene camera is placed out in the level.
bool NearPlayer(const lt::RigidTransform& eye) {
    if (!g.profile.playerViewGate) return true;
    const lt::Object player = g.engine->ClientObject();
    lt::Vector body{};
    if (!player || !g.engine->GetPos(player, body)) return false;
    const double cm = Distance(eye.pos, body);
    if (cm <= g.profile.playerViewCm) return true;
    // How far, now and then, so a cinematic camera can be told from a player
    // object that is not where the camera rides.
    const auto now = std::chrono::steady_clock::now();
    if (now - g.awayLogged > std::chrono::seconds(10)) {
        g.awayLogged = now;
        log::Line("view: the camera at (%.0f, %.0f, %.0f) is %.0f cm from the player object 0x%p at (%.0f, %.0f, %.0f)", eye.pos.x,
                  eye.pos.y, eye.pos.z, cm, player, body.x, body.y, body.z);
    }
    return false;
}

std::string HeldBy(bool nearPlayer) {
    bool paused = false;
    if (g.profile.pausedGate && g.engine->SimulationPaused(paused) && paused) return "the game is paused";
    if (!nearPlayer) return "the camera is away from the player";
    for (const Gate& gate : g.profile.gates)
        if (std::string held = GateHolds(gate); !held.empty()) return held;
    return {};
}

// The eye starts inside the player's own collision, so a cast that does not
// skip it stops at once.
bool __cdecl SkipPlayer(lt::Object obj, void* player) { return obj != player; }

struct Hit {
    bool hit = false;
    lt::Vector point{}, normal{};
    double distance = 0;
};

// Solid things only, as a round or the player would meet them: a trigger or a
// volume stops neither.
Hit Trace(const lt::Vector& from, const lt::Vector& dir, double length) {
    lt::IntersectQuery q{};
    q.from = from;
    q.to = {static_cast<float>(from.x + dir.x * length), static_cast<float>(from.y + dir.y * length),
            static_cast<float>(from.z + dir.z * length)};
    q.flags = lt::kIntersectObjects | lt::kIgnoreNonSolid | lt::kIntersectHPoly;
    q.filterFn = &SkipPlayer;
    q.userData = g.engine->ClientObject();
    lt::IntersectInfo info{};
    info.poly = lt::kInvalidPoly;
    Hit h;
    if (!g.engine->Intersect(q, info)) return h;
    h.hit = true;
    h.point = info.point;
    h.normal = info.plane.normal;
    const lt::Vector d{info.point.x - from.x, info.point.y - from.y, info.point.z - from.z};
    h.distance = Dot(d, dir);
    return h;
}

// The engine's line cast in the shared frame, for the line sweep.
cam::LineHit LineCast(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float length) {
    const Hit h = Trace(FromShared(Vec3{start.x, start.y, start.z}), FromShared(Vec3{direction.x, direction.y, direction.z}), length);
    cam::LineHit out;
    out.queried = true;
    out.hit = h.hit;
    out.distance = static_cast<float>(h.distance);
    const Vec3 n = ToShared(h.normal);
    out.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    return out;
}

// Where the shot lands: it leaves the clean eye along the clean facing, and
// lands on what it meets within `reach`, else at `reach`.
lt::Vector AimPoint(const lt::RigidTransform& clean, double reach) {
    const lt::Vector dir = Forward(clean.rot);
    const Hit hit = Trace(clean.pos, dir, reach);
    const double d = hit.hit ? hit.distance : reach;
    return {static_cast<float>(clean.pos.x + dir.x * d), static_cast<float>(clean.pos.y + dir.y * d),
            static_cast<float>(clean.pos.z + dir.z * d)};
}

// Runs the pose applier on the view the game placed, `location` and `rotation`,
// which come back as the view to draw. `key` tells the applier's views apart.
void ComputePose(const void* key, Vec3& location, Rot& rotation, double fovYRad, bool nearPlayer) {
    if (g.profile.zoom.base) {
        const auto base = ReadValue(*g.profile.zoom.base);
        g.applier->SetZoomBase(base && *base > 0 ? *base : 0.0);
    }
    uht::view::LeanQuery lean;
    if (g.profile.collision.enabled) lean = {&cam::LineSweepTravelQuery, &g.sweep};
    std::function<bool()> aiming;
    if (g.profile.ads) aiming = [] { return AnyTruthy(g.profile.ads->aiming); };
    g.fovDeg = fovYRad * 180.0 / kPi;
    g.applier->Compute(reinterpret_cast<std::uintptr_t>(key), location, rotation, g.fovDeg, [&] { return HeldBy(nearPlayer); }, lean,
                       aiming);
}

// The free look marker, while the aim mode wants one with the sights up: on
// where the shot lands, in the frame drawn from `drawn` with these full fields
// of view (radians).
void PublishMarker(const lt::RigidTransform& clean, const lt::RigidTransform& drawn, double fovX, double fovY) {
    const float opacity = g.applier->MarkerOpacity();
    ScreenPoint at;
    if (!(opacity > 0) || !uht::view::AimMarkerDraws() ||
        !Project(drawn, AimPoint(clean, uht::view::kAimCastCm), fovX, fovY, at)) {
        uht::view::PublishAimMarker(false, 0, 0, 0);
        return;
    }
    uht::view::PublishAimMarker(true, static_cast<float>(2 * at.x - 1), static_cast<float>(1 - 2 * at.y), opacity);
}

// The shot leaves the clean eye along the clean facing. Where it lands belongs
// where that point falls in the frame drawn, which the engine's own projection
// of the camera, holding the drawn transform, gives.
void PlaceReticle(void* renderer, lt::Object camera, const lt::RigidTransform& clean) {
    const lt::Vector target = AimPoint(clean, g.profile.reticle->distanceCm);
    const lt::Vector toTarget{target.x - g.drawn.pos.x, target.y - g.drawn.pos.y, target.z - g.drawn.pos.z};
    std::uint32_t w = 0, h = 0;
    lt::Vector screen{};
    if (Dot(toTarget, Forward(g.drawn.rot)) <= 0 || !g.engine->RenderTargetDims(w, h) || w < 2 || h < 2 ||
        g_project(renderer, nullptr, camera, &target, &screen) != lt::kOk) {
        reticle::Restore();
        return;
    }
    reticle::Place(screen.x * static_cast<float>(w - 1), screen.y * static_cast<float>(h - 1), w, h);
}

// Once, on the game thread: the client's other interfaces, and a refusal in a
// multiplayer host.
bool Ready() {
    if (g.connected) return true;
    if (g.failed) return false;
    try {
        g.engine->Connect(g.exe);
    } catch (const std::exception& e) {
        log::Line("view: %s; the pose is off for this session", e.what());
        g.failed = true;
        return false;
    }
    if (g.engine->MultiplayerExe().value_or(false)) {
        log::Line("view: this is the engine's multiplayer executable; the pose is off for this session");
        g.failed = true;
        return false;
    }
    g.connected = true;
    if (g.engine->Generation() == lt::Generation::Fear2)
        log::Line("view: the engine's %s is the executable's own", lt::fear2::kTimerName);
    else
        log::Line("view: the engine's timer, model and common interfaces are the executable's own");
    return true;
}

void StandDown() {
    g.live = false;
    if (g.profile.ads) uht::view::PublishAimMarker(false, 0, 0, 0);
    if (g.profile.reticle && g.profile.reticle->Flash()) {
        flash::Release();
    } else if (g.profile.reticle) {
        reticle::Restore();
        std::uint32_t w = 0, h = 0;
        if (g.engine->RenderTargetDims(w, h) && w >= 2 && h >= 2) reticle::FindCentreAgain(w, h);
    }
    carried::StandDown();
}

std::int32_t __fastcall RenderCameraDetour(void* self, void* edx, lt::Object camera, const char* technique) {
    lt::RigidTransform clean{};
    if (t_drawing || !camera || !Ready() || !g.engine->GetTransform(camera, clean)) return g_render(self, edx, camera, technique);
    const bool nearPlayer = NearPlayer(clean);
    // Some other camera: one the player's view is not drawn from.
    if (!nearPlayer && camera != g.playerCamera) return g_render(self, edx, camera, technique);
    g.playerCamera = camera;

    float fovX = 0, fovY = 0;
    g.engine->CameraFov(camera, fovX, fovY);
    Vec3 location = ToShared(clean.pos);
    Rot rotation = ToShared(clean.rot);
    ComputePose(camera, location, rotation, fovY, nearPlayer);

    pose::HeadPose last;
    const bool posed = g.applier->Last(last);
    if (!posed) {
        StandDown();
        return g_render(self, edx, camera, technique);
    }
    lt::RigidTransform drawn{FromShared(location), FromShared(rotation)};
    if (!g.engine->SetTransform(camera, drawn)) {
        StandDown();
        return g_render(self, edx, camera, technique);
    }
    g.live = true;
    g.drawn = drawn;
    if (g.profile.reticle) PlaceReticle(self, camera, clean);
    if (g.profile.ads) PublishMarker(clean, drawn, fovX, fovY);
    carried::Apply(camera, clean, drawn, last);
    t_drawing = true;
    const std::int32_t result = g_render(self, edx, camera, technique);
    t_drawing = false;
    carried::Restore();
    g.engine->SetTransform(camera, clean);
    return result;
}

// F.E.A.R. 2: where the clean aim lands, in the frame drawn from `drawn` with
// the camera's field of view, for the HUD movie's crosshair.
void AimFlashReticle(const lt::RigidTransform& clean, const lt::RigidTransform& drawn, const lt::fear2::Camera& camera) {
    const lt::Vector target = AimPoint(clean, g.profile.reticle->distanceCm);
    ScreenPoint at;
    if (Project(drawn, target, camera.fovX, camera.fovY, at)) flash::Aim(at);
    else flash::Release();
}

// F.E.A.R. 2: the head pose goes on the view for the length of the draw and
// comes off after it. The view is the game code's own copy of its camera, made
// for this call, so nothing the game reads between frames sees the pose. The
// carried light stays turned until the scene is rendered (RenderSceneDetour).
bool __fastcall SceneViewDetour(void* self, void* edx, lt::RigidTransform* view, lt::fear2::Camera* camera, void* a3, float f4,
                                 float f5) {
    const auto original = [&] { return g_sceneView(self, edx, view, camera, a3, f4, f5); };
    if (t_drawing || t_sceneAgain || !view || !camera || !Ready()) return original();
    // A zoomed view need not keep the picture's tangents in proportion, and the HUD
    // hides the crosshair while zoomed, so the shape is the unzoomed view's.
    if (g.profile.reticle) {
        const std::optional<bool> zoomed = Zoomed(camera->fovY * 180 / kPi, g.applier->ZoomBase());
        if (zoomed && !*zoomed) flash::NotePicture(std::tan(camera->fovX / 2) / std::tan(camera->fovY / 2));
    }
    const lt::RigidTransform clean = *view;
    const bool nearPlayer = NearPlayer(clean);
    Vec3 location = ToShared(clean.pos);
    Rot rotation = ToShared(clean.rot);
    ComputePose(camera, location, rotation, camera->fovY, nearPlayer);
    pose::HeadPose last;
    if (!g.applier->Last(last)) {
        StandDown();
        return original();
    }
    const lt::RigidTransform drawn{FromShared(location), FromShared(rotation)};
    g.live = true;
    g.drawn = drawn;
    if (g.profile.reticle) AimFlashReticle(clean, drawn, *camera);
    if (g.profile.ads) PublishMarker(clean, drawn, camera->fovX, camera->fovY);
    *view = drawn;
    carried::Apply(nullptr, clean, drawn, last);
    t_drawing = true;
    const bool result = original();
    t_drawing = false;
    *view = clean;
    return result;
}

bool __fastcall RenderSceneDetour(void* self, void* edx) {
    const bool result = g_renderScene(self, edx);
    carried::Restore();
    return result;
}

bool __fastcall SceneAgainDetour(void* self, void* edx, lt::RigidTransform* view, lt::fear2::Camera* camera, void* models,
                                 lt::fear2::Camera* modelCamera, void* a5, float f6, float f7) {
    t_sceneAgain = true;
    const bool result = g_sceneAgain(self, edx, view, camera, models, modelCamera, a5, f6, f7);
    t_sceneAgain = false;
    return result;
}

// The HUD pins some of its elements to world positions by projecting them
// through the player's camera after the world is drawn; they belong where those
// positions are in the frame the player sees.
std::int32_t __fastcall WorldPosToScreenPosDetour(void* self, void* edx, lt::Object camera, const lt::Vector* world, lt::Vector* screen) {
    lt::RigidTransform clean{};
    if (t_drawing || !g.live || camera != g.playerCamera || !g.engine->GetTransform(camera, clean) ||
        !g.engine->SetTransform(camera, g.drawn))
        return g_project(self, edx, camera, world, screen);
    const std::int32_t result = g_project(self, edx, camera, world, screen);
    g.engine->SetTransform(camera, clean);
    return result;
}

}  // namespace

void Install(Engine& engine, const Module& exe, const std::vector<Module>& gameModules, uht::view::Session& session,
             const Config& config, Profile profile) {
    g.engine = &engine;
    g.exe = exe;
    g.profile = std::move(profile);
    const Profile& p = g.profile;
    const bool fear2 = engine.Generation() == lt::Generation::Fear2;
    if (p.reticle && p.reticle->Flash() != fear2)
        throw std::runtime_error(fear2 ? "F.E.A.R. 2's crosshair is a clip of its HUD movie: [reticle] names its clip"
                                       : "F.E.A.R.'s crosshair is a HUD item: [reticle] names its class");
    if (p.flash && !fear2) throw std::runtime_error("[flash] reaches F.E.A.R. 2's Scaleform HUD movie; this engine has none");
    CheckFits(p, engine.Generation(), engine.Fear());
    g.applier.emplace(session);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);
    g.applier->SetHorizonLean(p.position.horizon);
    g.applier->SetZoomCompensation(p.zoom.enabled);
    if (p.ads)
        g.applier->SetZoomReferenceCountsAiming(
            std::any_of(p.ads->aiming.begin(), p.ads->aiming.end(), [](const Path& a) { return a.root == Path::Root::View; }));
    g.sweep.cast = &LineCast;
    g.sweep.settings.radius = static_cast<float>(p.collision.radiusCm);

    const auto onOff = [](bool b) { return b ? "on" : "off"; };
    log::Line("profile: %s%s%s; engine gates paused %s, player view %s (%.0f cm); %zu game gates", p.source.c_str(),
              p.name.empty() ? "" : ", ", p.name.c_str(), onOff(p.pausedGate), onOff(p.playerViewGate), p.playerViewCm,
              p.gates.size());
    for (const Gate& gate : p.gates) log::Line("profile: gate %s holds the pose off as '%s'", gate.path.text.c_str(), gate.reason.c_str());
    if (p.collision.enabled) log::Line("lean: kept %.0f cm off walls by the engine's IntersectSegment", p.collision.radiusCm);
    else log::Line("lean: the profile turns lean collision off");
    if (!p.zoom.enabled) log::Line("zoom: compensation off, a zoomed view magnifies the head pose");
    else if (p.zoom.base) log::Line("zoom: compensated against %s", p.zoom.base->text.c_str());
    // The free look with a marker aim mode draws it over the frame on Direct3D 9,
    // which both engines draw with.
    if (p.ads) uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9");
    carried::Install(engine, p, gameModules, config.light.multiplier);

    if (engine.Generation() == lt::Generation::Fear2) {
        void* const scene = engine.SceneViewAddress();
        cameraunlock::hooks::InstallHookOrThrow(scene, reinterpret_cast<void*>(&SceneViewDetour), reinterpret_cast<void**>(&g_sceneView), "ILTRenderer scene view");
        log::Line("view: detoured F.E.A.R. 2's ILTRenderer scene view (slot %zu) at 0x%p", lt::fear2::renderer_slot::SceneView, scene);
        void* const again = engine.SceneAgainAddress();
        cameraunlock::hooks::InstallHookOrThrow(again, reinterpret_cast<void*>(&SceneAgainDetour), reinterpret_cast<void**>(&g_sceneAgain), "ILTRenderer scene again");
        log::Line("view: the scene F.E.A.R. 2 draws again with its view models (slot %zu) keeps the game's view", lt::fear2::renderer_slot::SceneAgain);
        void* const render = engine.RenderSceneAddress();
        cameraunlock::hooks::InstallHookOrThrow(render, reinterpret_cast<void*>(&RenderSceneDetour), reinterpret_cast<void**>(&g_renderScene), "ILTRenderer render scene");
        log::Line("view: the carried light stays turned until F.E.A.R. 2's scene is rendered (ILTRenderer slot %zu at 0x%p)",
                  lt::fear2::renderer_slot::RenderScene, render);
        return;
    }
    void* const render = engine.RenderCameraAddress();
    void* const project = engine.WorldPosToScreenPosAddress();
    // The projection first: RenderCamera's detour calls it once it is in.
    cameraunlock::hooks::InstallHookOrThrow(project, reinterpret_cast<void*>(&WorldPosToScreenPosDetour), reinterpret_cast<void**>(&g_project),
                                            "ILTRenderer::WorldPosToScreenPos");
    cameraunlock::hooks::InstallHookOrThrow(render, reinterpret_cast<void*>(&RenderCameraDetour), reinterpret_cast<void**>(&g_render), "ILTRenderer::RenderCamera");
    log::Line("view: detoured ILTRenderer::RenderCamera at 0x%p and WorldPosToScreenPos at 0x%p", render, project);
}

}  // namespace uht::lithtech::view
