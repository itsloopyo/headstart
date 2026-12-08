// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <exception>
#include <memory>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "feature_log.h"
#include "game.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::maxfx {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

uht::view::LeanQuery SetupLean(const profile::Profile& p) {
    if (!p.collision.enabled) {
        feature::Off("lean-collision", "the profile turns collision off");
        return {};
    }
    std::string why;
    const std::optional<uht::view::LeanQuery> q = lean::Query(p.collision.radiusCm, why);
    if (!q) {
        feature::Off("lean-collision", why);
        return {};
    }
    feature::On("lean-collision");
    return *q;
}

// What widening takes, where the profile asks for it and the engine's code is
// the shape it is read from; the Widescreen setting is offered only then.
std::optional<game::Widen> FindWiden(const profile::Profile& p) {
    if (!p.widescreen) {
        feature::Off("widescreen", "the profile has no [widescreen]");
        return std::nullopt;
    }
    try {
        return game::FindWiden();
    } catch (const std::exception& e) {
        feature::Off("widescreen", std::string("the game's 4:3 picture stays stretched, as ") + e.what());
        return std::nullopt;
    }
}

void ReportFeatures(const profile::Profile& p) {
    if (p.gates.empty()) feature::Off("gates", "the profile names no [[gate]]");
    else feature::On("gates");
    if (p.crosshair.rfind("backend:", 0) == 0) feature::On("crosshair");
    else feature::Off("crosshair", p.crosshair.empty() ? std::string("the profile does not say where the crosshair is drawn") : p.crosshair);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (p.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "the profile names no [ads] aiming"));
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the MAX-FX backend does not turn the character's head yet");
    absent("light-follow", "the MAX-FX backend follows no light");
    feature::Off("first-person", "the MAX-FX backend has no first person view yet");
}

}  // namespace

void RunBackend(HMODULE self) {
    const game::Engine engine = game::Find();
    log::Line("game: e2mfc.dll at %p: a P_BaseObject's matrix at 0x%x, position at 0x%x and parent at 0x%x, a P_Camera's field of view at 0x%x",
              static_cast<void*>(engine.e2mfc), engine.rows, engine.position, engine.parent, engine.fov);
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    const std::optional<game::Widen> widen = FindWiden(gameProfile);
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.widescreen = widen.has_value();
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*g_trackers, config, gameProfile, engine, SetupLean(gameProfile), widen);
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::maxfx
