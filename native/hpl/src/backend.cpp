// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "follow.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::hpl {
namespace {

namespace log = cameraunlock::logging;
namespace code = ::uht::lionhead::code;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T>
void LogPart(const char* what, const found::Part<T>& part) {
    if (part.value) log::Line("game: found %s", what);
    else log::Line("game: did not find %s: %s", what, part.why.c_str());
}

// Every address the backend uses, read from the game's own code. Without the
// core there is no camera, and that throws.
void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    if (c.generation == found::Generation::Hpl2) {
        log::Line("game: HPL2: found the scene's render (%p), the global object ([%p] + 0x%X player, + 0x%X camera), the input state, the "
                  "player's active flag and %zu script functions in %llu ms",
                  reinterpret_cast<void*>(c.render), reinterpret_cast<void*>(c.base), static_cast<unsigned>(c.player),
                  static_cast<unsigned>(c.playerCamera), f.scripts.size(), GetTickCount64() - started);
        LogPart("the crosshair's draw", f.crosshair);
    } else {
        log::Line("game: HPL1: found the scene's cull (%p) and render (%p), its camera (+0x%X) and world (+0x%X), the global object ([%p] + 0x%X "
                  "player), the button handler's state and %zu panel tests, the player's active flag and %zu script functions in %llu ms",
                  reinterpret_cast<void*>(c.updateRenderList), reinterpret_cast<void*>(c.render), static_cast<unsigned>(c.sceneCamera),
                  static_cast<unsigned>(c.sceneWorld), reinterpret_cast<void*>(c.base), static_cast<unsigned>(c.player), c.buttons.panels.size(),
                  f.scripts.size(), GetTickCount64() - started);
        LogPart("the crosshair's draw", f.cursor);
    }
    LogPart("the physics world's ray cast (lean collision and the crosshair's aim)", f.physics);
    LogPart("the player's hands (the held models a [[follow]] turns or [held] carries)", f.hands);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    const auto absent = [&](const char* name, const std::string& otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.physics.value) feature::Off("lean-collision", "the physics world's ray cast was not found: " + f.physics.why);
    else feature::On("lean-collision");
    if (const std::string why = view::CrosshairOff(); why.empty()) feature::On("crosshair");
    else absent("crosshair", why);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    absent("head", "the HPL backend does not turn the player's model's head");
    if (const std::string why = follow::Off(); why.empty()) feature::On("light-follow");
    else absent("light-follow", why);
    if (!p.carried.empty()) {
        if (f.hands.value) feature::On("weapon-view");
        else feature::Off("weapon-view", "the player's hands were not found, so a lean leaves the arms behind the eye: " + f.hands.why);
    }
    feature::Off("ads", uht::profile::AdsOff(p, "the profile names no sights the game has"));
    feature::Off("first-person", "the game is played in first person");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    // The backend's own gate on the player's active flag holds the pose while
    // a script holds the player, and CutsceneTracking lifts it.
    defaults.cutscenes = true;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*g_trackers, config, gameProfile);
    ReportFeatures(gameProfile, found::Get());
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::hpl
