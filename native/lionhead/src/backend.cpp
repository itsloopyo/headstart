// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "screen.h"
#include "trackers.h"
#include "view.h"

namespace uht::lionhead {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T>
void LogPart(const char* what, const found::Part<T>& part) {
    if (part.value) log::Line("game: found %s", what);
    else log::Line("game: no %s: %s", what, part.why.c_str());
}

// Every address the backend uses, read from the game's own code. Without the
// core there is no camera, and that throws.
void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    log::Line("game: found the camera builders (%p, %p), the view (%p), its eye (%p), the render's scaled view (%p) and "
              "the screen-to-world ray (%p) in %llu ms",
              reinterpret_cast<void*>(c.build), reinterpret_cast<void*>(c.buildScripted), reinterpret_cast<void*>(c.view),
              reinterpret_cast<void*>(c.eye), reinterpret_cast<void*>(c.scaled), reinterpret_cast<void*>(c.screenToWorld),
              GetTickCount64() - started);
    LogPart("the cursor pick", f.pick);
    LogPart("the name box's setup", f.nameBox);
    LogPart("the camera marker's world to screen", f.castBack);
    LogPart("the glow of a miracle's gesture", f.gestureGlow);
    LogPart("the sea's draw", f.sea);
    LogPart("the land's height and the camera volumes", f.land);
    LogPart("the frontend's active panel (the menu gate)", f.menu);
    LogPart("the camera's mode (the script camera gate)", f.scriptCamera);
    LogPart("the game's session (the multiplayer gate)", f.multiplayer);
    LogPart("the game's screen", f.display);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& gameProfile, const found::Found& f) {
    if (!gameProfile.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.land.value) feature::Off("lean-collision", "the land's height was not found: " + f.land.why);
    else feature::On("lean-collision");
    // The hand is the game's cursor: it is put where the cursor's ray meets the
    // world, and drawn there, so it sits on what it will pick up.
    if (f.pick.value) feature::On("crosshair");
    // The FOV never changes; the zoom is the camera's distance, which the lean follows.
    if (gameProfile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off, so the lean keeps its size as the camera pulls back");
    feature::Off("head", "the player is a god with no body, only the hand");
    feature::Off("light-follow", "the god carries no light");
    feature::Off("ads", uht::profile::AdsOff(gameProfile, "there are no sights"));
    feature::Off("first-person", "the god's camera is the player's own view, flown with the mouse; there is no body to put it in");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the Lionhead backend holds the pose whenever a script has the camera, which cannot tell a cutscene from other "
        "scripted camera work";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    const found::Found& f = found::Get();
    uht::view::LeanQuery leanQuery;
    if (gameProfile.collision.enabled && f.land.value) leanQuery = lean::Query();
    if (!f.pick.value) uht::hold::Missing("crosshair", "the cursor pick, which puts the hand on what the drawn view has under the cursor, was not found: " + f.pick.why);
    view::Install(*g_trackers, config, gameProfile, leanQuery);
    if (!gameProfile.desktopSize) log::Line("screen: the profile leaves the game at its own resolution");
    else if (f.display.value) {
        // Head tracking goes on without it.
        try {
            screen::Install(*f.display.value);
        } catch (const std::exception& e) {
            log::Line("screen: the game stays at its own resolution: %s", e.what());
        }
    } else log::Line("screen: the game stays at its own resolution: %s", f.display.why.c_str());
    ReportFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::lionhead
