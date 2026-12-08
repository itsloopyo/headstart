// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include <cameraunlock/memory/pe_image.h>
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::odyssey {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

// What discovery found, `started` the tick it began at.
void LogFound(const found::Found& f, ULONGLONG started) {
    const found::Camera& c = f.camera;
    if (f.look.value)
        log::Line("game: found the free look (model +0x%X, camera +0x%X in a camera mode, node lookup at vtable +0x%X, the camera's mode at +0x%X)",
                  f.look.value->modelInMode, f.look.value->cameraInMode, f.look.value->node, f.look.value->modeInCamera);
    else
        log::Line("game: the free look was not found: %s", f.look.why.c_str());
    if (f.head.value)
        log::Line("game: found the head look-at (model vtable +0x%X, RVA 0x%X, controller +0x%X (vtable RVA 0x%X, stopped flag +0x%X), its "
                  "target +0x%X, the node's world point at vtable +0x%X, attached models +0x%X, their count +0x%X)",
                  f.head.value->lookAt, f.head.value->builder, f.head.value->controllerInModel, f.head.value->controllerVtable,
                  f.head.value->stoppedInController, f.head.value->targetInController, f.head.value->nodeWorld, f.head.value->children,
                  f.head.value->childCount);
    else
        log::Line("game: the head look-at was not found: %s", f.head.why.c_str());
    if (f.parts.value)
        log::Line("game: found a model's parts (root +0x%X; a part's node +0x%X, children +0x%X, their count +0x%X, its draw at vtable +0x%X)",
                  f.parts.value->root, f.parts.value->node, f.parts.value->children, f.parts.value->childCount, f.parts.value->draw);
    else
        log::Line("game: a model's parts were not found: %s", f.parts.why.c_str());
    if (f.controls.value)
        log::Line("game: found the controls (keymap.2da's ActionLeft/Right %u and CameraRotateLeft/Right %u, keymap getter RVA 0x%X, the right button's mouse turn RVA 0x%X, Mouse Look option +0x%X +0x%X byte +0x%X "
                  "bit 0x%X, the camera's follow updates RVA 0x%X and 0x%X, the camera mode's mouse pitch turn RVA 0x%X)",
                  f.controls.value->moveSideways, f.controls.value->cameraRotate, f.controls.value->keymapValue, f.controls.value->mouseLookHeld, f.controls.value->optionsInClient, f.controls.value->optionsInGame,
                  f.controls.value->mouseLookByte, f.controls.value->mouseLookBit, f.controls.value->followUpdate,
                  f.controls.value->followUpdateWithArg, f.controls.value->mousePitch);
    else
        log::Line("game: the controls were not found: %s", f.controls.why.c_str());
    log::Line("game: found the camera's draw (+0x%X: position +0x%X, orientation +0x%X, fov +0x%X, near +0x%X, scene +0x%X) and the client's "
              "input class (+0x%X) in %llu ms",
              c.draw, c.position, c.orientation, c.fov, c.nearPlane, c.scene, f.client.inputClass, GetTickCount64() - started);
}

void LogFeatures(const found::Found& f, const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (!f.look.value) feature::Off("first-person", "the game's free look was not found: " + f.look.why);
    else feature::On("first-person");
    // The target marker and mouse picks go through the camera's projection,
    // unprojection and pick, which the view poses as the camera was drawn.
    feature::On("crosshair");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile does not say what the game lacks"));
    if (!p.head) feature::Off("head", "the profile has no [head]");
    else if (!f.head.value) feature::Off("head", "the game's head look-at was not found: " + f.head.why);
    else if (!f.look.value) feature::Off("head", "the game's free look was not found, so the head has no eyes to look from: " + f.look.why);
    else feature::On("head");
    feature::Off("light-follow", "the KotOR backend does not turn a carried light with the head");
    feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::uint32_t>(base));
    game::Init(base, image.Text());
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const found::Found f = found::Discover(image, std::filesystem::path(exe).parent_path());
    LogFound(f, started);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    // The dialogue input class holds conversations and the cutscenes the game
    // plays as conversations; movies and menus have classes of their own.
    defaults.cutscenes = true;
    const bool firstPerson = gameProfile.firstPerson && f.look.value;
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    if (gameProfile.collision.enabled) {
        setup.collisionRadiusCm = gameProfile.collision.radiusCm;
        setup.lean = lean::Query(f.camera, f.solids.value ? &*f.solids.value : nullptr, gameProfile.collision.radiusCm);
        if (!f.solids.value)
            log::Line("lean: doors and placeables were not found, so a lean is kept out of walls alone: %s", f.solids.why.c_str());
        else
            log::Line("lean: doors (object type %d) and placeables (%d) are kept out of too", f.solids.value->types.door, f.solids.value->types.placeable);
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
#endif
    hotkeys::Register(config, *g_trackers, false, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::odyssey
