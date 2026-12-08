// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <cmath>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "follow.h"
#include "frame.h"
#include "game_fov.h"
#include "gates.h"
#include "head.h"
#include "reticle.h"

namespace uht::hpl3::view {
namespace {

namespace log = ::cameraunlock::logging;

// cScene::RenderViewport(cViewport*, float frameTime, flags).
using RenderViewportFn = void(__fastcall*)(void* scene, std::uintptr_t viewport, float frameTime, unsigned flags);
RenderViewportFn g_original = nullptr;

struct State {
    const Game* game = nullptr;
    Profile profile;
    std::optional<Gates> gates;
    std::vector<Getter> aiming;
    std::optional<Getter> zoomBase;
    double leanMargin = 0;  // metres
};
State g;
std::optional<uht::view::PoseApplier> g_applier;
// GameFov on the game viewport's camera.
std::optional<uht::view::FovOverride> g_fov;

cameraunlock::camera::LeanObstruction LeanQuery(void*, const cameraunlock::math::Vec3& start,
                                                const cameraunlock::math::Vec3& direction, float maxDistance) {
    // The engine casts a line, not a sphere, so the stand-off is held along the
    // wall's normal: a lean at a glancing angle needs further to come within the
    // margin of the wall, and the reach grows to see it.
    // After amnesia-rebirth-headtracking src/lean_trace.cpp.
    constexpr double kMinApproachCos = 0.25;
    double s[3], d[3];
    FromShared({start.x, start.y, start.z}, s);
    FromShared({direction.x * kCmPerMetre, direction.y * kCmPerMetre, direction.z * kCmPerMetre}, d);
    const double margin = g.leanMargin;
    const double reach = maxDistance / kCmPerMetre + margin * (1.0 / kMinApproachCos - 1.0);
    cameraunlock::camera::LeanObstruction out;
    out.queried = true;
    const std::optional<Game::Hit> hit = g.game->ClosestBody(s, d, reach);
    if (!hit) return out;
    double cosine = std::fabs(d[0] * hit->normal[0] + d[1] * hit->normal[1] + d[2] * hit->normal[2]);
    if (!(cosine > kMinApproachCos)) cosine = kMinApproachCos;
    out.blocked = true;
    out.distance = static_cast<float>(std::fmax(0.0, hit->distance - margin / cosine) * kCmPerMetre);
    return out;
}

// The interaction ray leaves the clean eye along the clean forward axis. What
// it meets is found here, so that a lean, which draws from another eye, moves
// the mark by the parallax the hit point has from there.
void PlaceReticle(std::uintptr_t camera, const CameraPose& clean, const CameraPose& drawn, double fovRadians) {
    const Game& game = *g.game;
    double forward[3];
    Forward(clean.yaw, clean.pitch, forward);
    const double reach = g.profile.reticle->distanceCm / kCmPerMetre;
    const std::optional<Game::Hit> hit = game.ClosestBody(clean.pos, forward, reach);
    const double distance = hit ? hit->distance : reach;
    const double target[3] = {clean.pos[0] + forward[0] * distance, clean.pos[1] + forward[1] * distance,
                              clean.pos[2] + forward[2] * distance};
    double x, y;
    if (Project(drawn, target, fovRadians, game.Aspect(camera), x, y)) reticle::Place(x, y);
    else reticle::Hide();
}

// Puts the game's own FOV back on the camera after the draw, when GameFov changed it.
struct FovBack {
    const Game& game;
    std::uintptr_t camera;
    double fov;
    bool on;
    ~FovBack() {
        if (on) game.WriteFov(camera, fov);
    }
};

// The bones and lights go back even when the draw throws, so the next frame
// never takes a turned pose for the game's own.
struct PutBack {
    ~PutBack() {
        head::Restore();
        follow::Restore();
    }
};

void __fastcall RenderViewportDetour(void* scene, std::uintptr_t viewport, float frameTime, unsigned flags) {
    const Game& game = *g.game;
    const std::uintptr_t camera = viewport ? game.ViewportCamera(viewport) : 0;
    // A camera texture (a monitor, a mirror) renders its own viewport; only the
    // game's is the player's view.
    if (!camera || viewport != game.Viewport()) {
        g_original(scene, viewport, frameTime, flags);
        return;
    }
    Roots roots;
    roots.viewport = viewport;
    roots.camera = camera;
    roots.map = game.CurrentMap();
    roots.player = game.Player();

    const CameraPose clean = game.ReadPose(camera);
    const Vec3 cleanLocation = ToShared(clean.pos);
    const Rot cleanRotation = ToShared(clean);
    Vec3 location = cleanLocation;
    Rot rotation = cleanRotation;
    if (g.zoomBase) {
        const auto base = Read(*g.zoomBase, roots);
        const double baseDeg = base && *base > 0 ? (g.profile.zoomBaseDegrees ? *base : *base / kDeg) : 0.0;
        g_applier->SetZoomBase(baseDeg);
        g_fov->SetBase(baseDeg);
    }
    const auto aiming = [&] { return AnyTruthy(g.aiming, roots); };
    uht::view::LeanQuery lean;
    if (g.profile.collision.enabled) lean.query = &LeanQuery;
    // Read once a frame, for the pose and for GameFov's reference.
    std::optional<std::string_view> held;
    const auto heldBy = [&] {
        if (!held) held = g.gates->HeldBy(roots);
        return *held;
    };
    const double gameFov = game.FovRadians(camera);
    g_applier->Compute(camera, location, rotation, gameFov / kDeg, [&] { return std::string(heldBy()); }, lean,
                       g.aiming.empty() ? std::function<bool()>() : std::function<bool()>(aiming));

    const std::optional<CameraPose> posed = Posed(clean, cleanLocation, cleanRotation, location, rotation);
    // GameFov: cCamera's FOV is vertical radians. The applier was given the game's own, so zoom
    // compensation is the same at any GameFov; the draw and the crosshair take the rescaled one.
    double drawnFov = gameFov;
    if (game.WritesFov())
        // A frame a gate holds (a menu, a load, a scripted camera) is kept out of the un-zoomed reference too: its camera is not the play camera.
        drawnFov = g_fov->Draw(gameFov / kDeg, (!g.aiming.empty() && aiming()) || !heldBy().empty(), ::cameraunlock::camera::FovAxis::Vertical, 1.0) * kDeg;
    const bool widened = drawnFov != gameFov;
    const FovBack fovBack{game, camera, gameFov, widened};
    if (widened) game.WriteFov(camera, drawnFov);
    if (!posed) {
        if (g.profile.reticle) reticle::Leave();
        g_original(scene, viewport, frameTime, flags);
        return;
    }
    const CameraPose& drawn = *posed;
    if (g.profile.reticle) PlaceReticle(camera, clean, drawn, drawnFov);
    const PutBack putBack;
    if (!g.profile.follows.empty()) follow::Apply(roots.map, clean, drawn);
    if (g.profile.head) head::Apply(roots.map, clean, drawn);
    game.WritePose(camera, drawn);
    g_original(scene, viewport, frameTime, flags);
    game.WritePose(camera, clean);
}

void LogProfile(const Profile& p) {
    const auto onOff = [](bool b) { return b ? "on" : "off"; };
    log::Line("profile: %s%s%s; engine gates paused %s, player active %s, player's camera %s; %zu game gates",
              p.source.c_str(), p.name.empty() ? "" : ", ", p.name.c_str(), onOff(p.pausedGate),
              onOff(p.playerActiveGate), onOff(p.playerCameraGate), p.gates.size());
    g.gates->Log();
    if (p.collision.enabled) log::Line("lean: kept %.0f cm off walls by cLux GetClosestBody", p.collision.radiusCm);
    else log::Line("lean: the profile turns lean collision off");
    if (!p.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
    if (!p.zoom.enabled) log::Line("zoom: compensation off, a zoomed view magnifies the head pose");
    else if (g.zoomBase)
        log::Line("zoom: compensated against %s, in %s", g.zoomBase->Of().text.c_str(), p.zoomBaseDegrees ? "degrees" : "radians");
    if (p.ads) {
        std::string any;
        for (const Getter& a : g.aiming) any += (any.empty() ? "" : " or ") + a.Of().text;
        log::Line("ads: sights are up while %s; the aim mode says what that does", any.c_str());
    }
}

// The feature lines; a feature the game itself lacks is off in the profile's words.
void ReportFeatures(const Profile& p) {
    const auto off = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    if (p.head) feature::On("head");
    else off("head", "no profile names the body whose head turns");
    if (p.reticle) feature::On("crosshair");
    else off("crosshair", "the profile has no [reticle] saying how the crosshair is drawn");
    if (!p.follows.empty()) feature::On("light-follow");
    else off("light-follow", "no profile names a light that turns with the head");
    if (p.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (p.ads) feature::On("ads");
    else off("ads", "no profile says when the sights are up");
}

}  // namespace

void Install(const Game& game, const Registry& registry, std::uintptr_t moduleBase, uht::view::Session& session,
             const Config& config, Profile profile) {
    g.game = &game;
    g.profile = std::move(profile);
    const Profile& p = g.profile;
    g.gates.emplace(game, registry, p);
    if (p.ads) g.aiming = Resolve(registry, p.ads->aiming);
    if (p.zoom.base) g.zoomBase.emplace(registry, *p.zoom.base);
    g.leanMargin = p.collision.radiusCm / kCmPerMetre;

    g_applier.emplace(session);
    g_fov.emplace("the view", p.keepGameFov);
    if (!game.WritesFov()) log::Line("fov: cCamera::SetFOV's rebuild bytes were not found; GameFov is not drawn");
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);
    g_applier->SetHorizonLean(p.position.horizon);
    g_applier->SetZoomCompensation(p.zoom.enabled);
    LogProfile(p);

    // Before the detour goes live, so a draw never reaches one half set up.
    if (!p.follows.empty()) follow::Install(game.Found(), p.follows, config.light.multiplier);
    if (p.head) head::Install(game.Found(), *p.head);

    cameraunlock::hooks::InitializeHooksOrThrow();
    // The reticle too, which refuses a build that lacks its half: once the view
    // is detoured a refusal would leave it posed with no hotkeys to stop it.
    if (p.reticle) reticle::Install(game.Found(), *p.reticle, moduleBase);
    else log::Line("reticle: the profile has no [reticle]; the game's crosshair stays where it draws it");
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(game.Found().renderViewport), reinterpret_cast<void*>(&RenderViewportDetour),
                                            reinterpret_cast<void**>(&g_original), "cScene::RenderViewport");
    log::Line("view: detoured cScene::RenderViewport at RVA 0x%llx; the pose goes onto the game viewport's camera "
              "for its draw",
              static_cast<unsigned long long>(game.Found().renderViewport - moduleBase));
    ReportFeatures(p);
}

}  // namespace uht::hpl3::view
