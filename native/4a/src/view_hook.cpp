// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "view_shared.h"

namespace uht::four_a::view {

namespace log = ::cameraunlock::logging;

void SayFeatures(const Resolved& resolved, const profile::Profile& prof, bool follows) {
    const bool renderCamera = resolved.pipeline.kind == BuilderKind::RenderCamera;
    const bool projection = g_context.projectionM11 != 0;
    feature::Off("head", "the 4A backend does not turn the character's head");
    // The game draws its crosshair (g_show_crosshair) through the view-projection
    // the builder made from the head-turned camera, on the point the clean aim
    // marks: seen on the original game at yaw 35 and pitch 20, and on the
    // Enhanced Edition at yaw 30, yaw -25 pitch 12 and yaw +-25 on one wall
    // point, in background rig runs. Only turns were seen; a lean against a near wall is not.
    // The Redux games draw theirs in the middle of the screen whatever the
    // view (g_show_crosshair), and the backend moves its ticks onto the clean
    // aim (render_camera_view.cpp, ElementDrawDetour).
    bool crosshairOn = false;
    const bool crosshairDeclared = prof.crosshair.rfind("backend:", 0) == 0;
    const auto crosshairOff = [crosshairDeclared](const std::string& why) {
        if (crosshairDeclared) uht::hold::Missing("crosshair", why);
        else feature::Off("crosshair", why);
    };
    if (!renderCamera) feature::On("crosshair");
    else if (resolved.crosshair.returns.empty()) crosshairOff("discovery did not find the crosshair's ticks, so it stays in the middle of the screen");
    else if (!projection) crosshairOff("discovery found no projection, so the crosshair stays in the middle of the screen");
    else crosshairOn = true;
    if (follows) feature::On("light-follow");
    else if (prof.follows.empty()) feature::Off("light-follow", "no profile names a carried light that turns with the head");
    else if (resolved.pipeline.narrow == 0) feature::Off("light-follow", "the render camera path hooks nothing that writes the carried light's rows");
    else feature::Off("light-follow", "discovery did not find " + prof.follows[0].component + " on this build");
    bool weaponViewOn = false, zoomOn = false;
    // A profile whose [game] weapon names the backend's correction holds the pose without it.
    const bool weaponDeclared = prof.weapon.rfind("backend:", 0) == 0;
    const auto weaponViewOff = [weaponDeclared](const std::string& why, const std::string& off) {
        if (weaponDeclared) uht::hold::Missing("weapon-view", why);
        else feature::Off("weapon-view", why + off);
    };
    if (renderCamera) {
        if (!resolved.hud.manager)
            weaponViewOff("discovery did not find where the hands and weapon are placed or their FOV", ", so they turn with the head");
        else if (!projection)
            weaponViewOff("discovery found no projection, so the hud's FOV is unknown", " and the hands and weapon turn with the head");
        else weaponViewOn = true;
    }
    feature::Off("lean-collision", "the 4A backend has no wall check, so a lean can go through walls");
    if (!prof.zoom.enabled) feature::Off("zoom", "the profile turns zoom compensation off");
    else if (!projection) feature::Off("zoom", "discovery found no projection to read in the view builder, so the FOV goes unread");
    else if (renderCamera) zoomOn = true;
    else feature::On("zoom");
    if (weaponViewOn && weaponDeclared) uht::hold::Require("weapon-view");
    if (crosshairOn && crosshairDeclared) uht::hold::Require("crosshair");
    if (renderCamera) {
        if (resolved.pick.camera) uht::hold::Installed("pick");
        else uht::hold::Missing("pick", "discovery did not find what the use key is aimed with, so what it takes follows the head");
        const bool promptOn = resolved.prompt.draw && projection;
        if (!promptOn)
            feature::Off("use-prompt", std::string("discovery ") + (resolved.prompt.draw ? "found no projection" : "did not find the use prompt's draw") +
                                           ", so it stays in the middle of the screen");
        SayOnLayoutCheck({zoomOn, weaponViewOn, weaponDeclared, crosshairOn, crosshairDeclared, promptOn, resolved.look.look != 0});
    }
    if (!g_context.aiming.empty()) feature::On("ads");
    else if (!prof.ads) feature::Off("ads", uht::profile::AdsOff(prof, "no profile says when the sights are up"));
    else feature::Off("ads", "discovery found none of the profile's aiming values on this build");
}

void Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof,
             double lightMultiplier) {
    g_context.base = moduleBase;
    g_context.block = moduleBase + resolved.pipeline.cameraBlock;
    g_context.projectionM11 = resolved.projectionM11;
    for (const profile::Gate& g : prof.gates) {
        const auto v = resolved.values.find(g.path);
        if (v != resolved.values.end()) {
            g_context.gates.push_back({g, v->second});
            continue;
        }
        g_context.gates.push_back({g, std::nullopt});
        if (g.unreadable == profile::Gate::Unreadable::Pass)
            log::Line("view: discovery did not find %s on this build, and its gate (%s) lets the pose through unread", g.path.c_str(),
                      g.reason.c_str());
        else
            log::Line("view: discovery did not find %s on this build, so its gate (%s) holds the pose throughout", g.path.c_str(),
                      g.reason.c_str());
    }
    if (prof.ads)
        for (const std::string& a : prof.ads->aiming)
            if (const auto v = resolved.values.find(a); v != resolved.values.end()) g_context.aiming.push_back(v->second);
    if (prof.follows.size() > 1) throw std::runtime_error("the 4A backend carries one [[follow]] object, and the profile names more");

    g_context.applier = new uht::view::PoseApplier(session);
    g_context.fov = new uht::view::FovOverride("the view", prof.keepGameFov);
    g_context.applier->SetHorizonLean(prof.position.horizon);
    g_context.applier->SetZoomCompensation(prof.zoom.enabled);

    cameraunlock::hooks::InitializeHooksOrThrow();
    // The render camera path hooks no narrowing and no row writer, so nothing turns a carried object's rows.
    bool follows = false;
    if (resolved.pipeline.kind == BuilderKind::RenderCamera) InstallRenderCamera(resolved, moduleBase);
    else follows = InstallBlock(resolved, moduleBase, prof, lightMultiplier);
    EnableHooks();
    log::Line("view: %zu gates, %zu aiming values, %s", g_context.gates.size(), g_context.aiming.size(),
              follows ? "one carried object" : "nothing carried");
    if (!g_context.projectionM11)
        log::Line("view: no projection, so the aim marker has no FOV to be placed with and stays hidden, and GameFov is not drawn");
    SayFeatures(resolved, prof, follows);
}

}  // namespace uht::four_a::view
