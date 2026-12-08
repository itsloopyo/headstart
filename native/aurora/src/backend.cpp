// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_frame.h"
#include "dev_input.h"
#endif

namespace uht::aurora {
namespace {

namespace log = cameraunlock::logging;
namespace code = ::uht::lionhead::code;

std::unique_ptr<uht::view::Trackers> g_trackers;

void LogFeatures(const found::Found& f, const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    // The game points with its mouse cursor. The HUD's markers and the
    // cursor's picks go through the camera's projection, unprojection and
    // hit check, which the view poses as the camera was drawn: right for a
    // cursor the player moves over the picture, wrong for one held at a fixed
    // screen point.
    feature::Off("crosshair",
                 "the game points with its mouse cursor, and its picks are posed as drawn; whether the over-the-shoulder camera picks from a fixed "
                 "screen point, which would then follow the head, has not been seen in a run");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile does not say what the game lacks"));
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (!f.player.value) feature::Off("first-person", "the player's model was not found: " + f.player.why);
    else feature::On("first-person");
    feature::Off("head", "the Witcher backend does not turn the player's head yet");
    feature::Off("light-follow", "the Witcher backend does not turn a carried light with the head");
    feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    game::Init(code.image().text);
    const found::Found f = found::Discover(code);
    const found::Camera& c = f.camera;
    const found::Client& cl = f.client;
    log::Line("game: found the camera (vtable %p: position +0x%X, orientation +0x%X, fov +0x%X, aspect +0x%X, near +0x%X, scene +0x%X), %zu of "
              "its draws, %zu of its reads, the scene's hit check (+0x%X) and the client ([[%p] + 0x%X], the module's camera +0x%X) in %llu ms",
              reinterpret_cast<void*>(c.vtable), c.position, c.orientation, c.fov, c.aspect, c.nearPlane, c.scene, c.draws.size(), c.reads.size(),
              c.sceneHitCheck, reinterpret_cast<void*>(cl.manager), cl.app, cl.moduleCamera, GetTickCount64() - started);
    log::Line("game: found the module's cut scene type at +0x%X (CST_NONE %d, CST_STANDARD %d)", cl.cutscene, cl.cutsceneNone, cl.cutsceneStandard);
    if (f.player.value) {
        log::Line("game: found the player's model (GetPlayerCreature %p, GetModel at vtable +0x%X for the body's index %d, GetPartPosition at "
                  "vtable +0x%X)",
                  reinterpret_cast<void*>(f.player.value->creature), f.player.value->model, f.player.value->body, f.player.value->partPosition);
        if (f.player.value->partScale)
            log::Line("game: found the model's SetPartScale at vtable +0x%X", f.player.value->partScale);
        else
            log::Line("game: the model's SetPartScale was not found, so first person hides no part: %s", f.player.value->partScaleWhy.c_str());
        if (f.player.value->setOrientation)
            log::Line("game: found the model's GetOrientation at vtable +0x%X and SetOrientation at +0x%X", f.player.value->getOrientation,
                      f.player.value->setOrientation);
        else
            log::Line("game: the model's orientation members were not found, so first person cannot turn the body to the view: %s",
                      f.player.value->orientationWhy.c_str());
    } else
        log::Line("game: the player's model was not found: %s", f.player.why.c_str());

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    if (gameProfile.firstPerson && gameProfile.firstPerson->cameraMode) {
        if (f.cameraMode.value)
            log::Line("game: found the camera mode setting at %p and SwitchCameraMode at %p", reinterpret_cast<void*>(f.cameraMode.value->setting),
                      reinterpret_cast<void*>(f.cameraMode.value->switchMode));
        else
            log::Line("game: the camera mode was not found, so first person plays in the camera mode the player picked: %s", f.cameraMode.why.c_str());
    }
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    // The module's cut scene type holds cut scenes, and CutsceneTracking
    // lifts it.
    defaults.cutscenes = true;
    const bool firstPerson = gameProfile.firstPerson && f.player.value;
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    if (gameProfile.collision.enabled && !f.camera.hitWhy.empty()) {
        feature::Off("lean-collision", "the scene's hit statuses were not found, so a lean can go through walls: " + f.camera.hitWhy);
    } else if (gameProfile.collision.enabled) {
        setup.collisionRadiusCm = gameProfile.collision.radiusCm;
        setup.lean = lean::Query(f.camera, gameProfile.collision.radiusCm);
        feature::On("lean-collision");
    } else {
        feature::Off("lean-collision", "the profile turns the wall check off, so a lean can go through walls");
    }
    profile::Profile drawn = gameProfile;
    if (!firstPerson) drawn.firstPerson.reset();
    view::Install(*g_trackers, config, drawn, setup);
    LogFeatures(f, gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
    dev::StartFrameGrab(dir);
#endif
    hotkeys::Register(config, *g_trackers, false, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::aurora
