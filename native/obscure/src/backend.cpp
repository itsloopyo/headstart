// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim.h"
#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "character.h"
#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "hud.h"
#include "input.h"
#include "lean.h"
#include "profile.h"
#include "remaster.h"
#include "torch.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev.h"
#include "dev_input.h"
#endif

namespace uht::obscure {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

// Every address and member offset the backend uses, read from the game's own
// code. Without the core there is no camera, and that throws.
void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    log::Line("game: found the level draw (%p), its camera and the players in %llu ms", reinterpret_cast<void*>(f.core.draw),
              GetTickCount64() - started);
    const auto report = [](const char* what, const auto& part) {
        if (part.value) log::Line("game: found %s", what);
        else log::Line("game: no %s: %s", what, part.why.c_str());
    };
    report("the display's frame (Present, device, 2D)", f.screen);
    report("the characters' bones and skinning", f.body);
    report("the guns and flashlights", f.items);
    report("the aim state", f.aim);
    report("the collision world's segment query", f.collision);
    report("the input's controllers", f.input);
    if (f.input.value && !f.input.value->nodesWhy.empty())
        log::Line("game: no mouse look or mouse wheel on the keyboard: the controller list's nodes were not read: %s", f.input.value->nodesWhy.c_str());
    report("the bound axes and the players' actions", f.actions);
    report("the HUD's draws", f.hud);
    report("the display's draw rect and the fields of view taken from its shape", f.wide);
    report("the file open", f.files);
#ifdef UHT_DEV_INPUT
    report("the dev watch's frame timer, frame rate and fog", f.dev);
#endif
    found::Install(std::move(f));
}

// Each feature's line: on, or off with the part of the game that was not found.
void ReportFeatures(const found::Found& f, const profile::Profile& gameProfile) {
    const std::string noBones = "the characters' bones were not found: " + f.body.why;
    const std::string noItems = "the guns and flashlights were not found: " + f.items.why;
    if (f.body.value) feature::On("head");
    else feature::Off("head", noBones);
    if (f.aim.value) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(gameProfile, "the aim state was not found in the game's code: " + f.aim.why));
    if (f.body.value) feature::On("first-person");
    else feature::Off("first-person", noBones);
    if (f.body.value && f.items.value && f.collision.value) feature::On("crosshair");
    if (f.items.value) feature::On("light-follow");
    else feature::Off("light-follow", noItems);
    if (!gameProfile.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.collision.value) feature::Off("lean-collision", "the collision world was not found: " + f.collision.why);
    else feature::On("lean-collision");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const found::Found& f = found::Get();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    // ObsCure always has first person (view.cpp), so its file carries FirstPersonKey.
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.firstPerson = true;
    defaults.cutscenesOff = "the ObsCure backend reads no [[gate]] of a profile's, so nothing tells a cutscene apart";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config, character::kPlayers);
    uht::view::LeanQuery leanQuery;
    if (gameProfile.collision.enabled && f.collision.value) {
        lean::Init(gameProfile.collision.radiusCm);
        leanQuery = lean::Query();
    }
    if (!f.body.value) uht::hold::Missing("crosshair", "the characters' bones were not found: " + f.body.why);
    else if (!f.items.value) uht::hold::Missing("crosshair", "the guns and flashlights were not found: " + f.items.why);
    else if (!f.collision.value)
        uht::hold::Missing("crosshair", "the collision world, which gives the look's point the gun is turned onto, was not found: " + f.collision.why);
    view::Install(*g_trackers, config, gameProfile, leanQuery);
    uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9 (its display is a CZoeDisplayDX9)");
    // A gun turned onto the look needs the look's point, from the collision world.
    if (f.items.value && f.collision.value) aim::Install();
    if (f.hud.value) hud::Install();
    else log::Line("hud: the HUDs are drawn across the whole window, split or not");
    if (f.items.value) torch::Install(config.light.multiplier);
    remaster::Install(gameProfile.remaster);
    ReportFeatures(f, gameProfile);
    if (!f.input.value) log::Line("view: a first-person look turns with nothing: %s", f.input.why.c_str());
    if (f.actions.value) input::InstallButtons();
    else log::Line("input: the mouse buttons press nothing in first person: %s", f.actions.why.c_str());
#ifdef UHT_DEV_INPUT
    dev::StartDevHooks(dir);
    uht::dev::StartIsolatedInputIfAsked(dir);
    remaster::StartDevWatch(dir);
#endif
    hotkeys::Register(config, *g_trackers, true, [] { view::ToggleFirstPerson(); });
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::obscure
