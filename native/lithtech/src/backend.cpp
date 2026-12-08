// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "carried.h"
#include "config.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "engine.h"
#include "flash_movie.h"
#include "hotkeys.h"
#include "image.h"
#include "interfaces.h"
#include "profile.h"
#include "reticle.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

// Injected at launch, the backend can be in before the engine has loaded its
// game code and connected it.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kPollEvery = std::chrono::milliseconds(500);
// How long F.E.A.R. 2's ILTModel holder, or the ClientFX effect module, is
// waited for once the client's holder is connected. GameClient loads the
// effect module as the engine starts it (OnEngineInitialized in the 1.08 SDK's
// GameClientShell.cpp), after the engine has connected its holders; every
// F.E.A.R. 2 run logged so far listed ClientFx.fxd when discovery completed.
constexpr auto kModelWait = std::chrono::seconds(10);

// The hook reads these for as long as the game runs.
std::optional<lithtech::Engine> g_engine;
std::unique_ptr<view::Trackers> g_trackers;

struct Discovered {
    std::vector<lithtech::Module> modules;  // the game modules, then the executable
    lithtech::Interfaces found;
};

// ClientFx.fxd exports fxDelete, and GameModules() keeps it among the game
// modules because it also exports SetMasterDatabase.
bool EffectModuleLoaded(const std::vector<lithtech::Module>& modules) {
    for (std::size_t i = 0; i + 1 < modules.size(); ++i)
        if (GetProcAddress(reinterpret_cast<HMODULE>(modules[i].base), "fxDelete")) return true;
    return false;
}

// Waits for the game code to hold a connected ILTClient and, a while longer,
// in F.E.A.R. 2 when `wantsModel` for its ILTModel, and when `wantsEffects`
// for the effect module its carried light runs; logs what it found.
Discovered Discover(bool wantsModel, bool wantsEffects) {
    const auto t0 = std::chrono::steady_clock::now();
    Discovered d;
    std::optional<std::chrono::steady_clock::time_point> clientAt;
    for (;;) {
        d.modules = lithtech::GameModules();
        d.found = lithtech::FindInterfaces(d.modules, d.modules.back());
        const lithtech::Interfaces& f = d.found;
        if (f.client && !clientAt) clientAt = std::chrono::steady_clock::now();
        const bool waited = clientAt && std::chrono::steady_clock::now() - *clientAt > kModelWait;
        const bool fear2 = f.generation == lithtech::lt::Generation::Fear2;
        const bool model = !fear2 || !wantsModel || f.model;
        const bool effects = !wantsEffects || EffectModuleLoaded(d.modules);
        if (f.client && model && effects) break;
        if (f.client && waited) {
            if (!effects)
                log::Line("discovery: no game module exports fxDelete %lld s after the client connected",
                          static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(kModelWait).count()));
            break;
        }
        if (!f.client && std::chrono::steady_clock::now() - t0 > kStartupWait)
            throw std::runtime_error("no game module holds a connected " + std::string(lithtech::lt::kClientName) +
                                     " after 3 minutes; " + std::to_string(d.modules.size() - 1) +
                                     " module(s) export SetMasterDatabase");
        std::this_thread::sleep_for(kPollEvery);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    log::Line("discovery: complete in %lld ms", static_cast<long long>(ms));
    for (std::size_t i = 0; i + 1 < d.modules.size(); ++i)
        log::Line("  game module %s at 0x%08X", d.modules[i].name.c_str(), static_cast<unsigned>(d.modules[i].base));
    for (const std::string& note : d.found.notes) log::Line("  %s", note.c_str());
    return d;
}

// The HUD movie values the gates, [ads] and [zoom] read, each once.
std::vector<std::string> FlashValuesRead(const lithtech::Profile& p) {
    std::vector<std::string> watched;
    lithtech::ForEachRead(p, [&](const lithtech::Path& path) {
        if (path.root == lithtech::Path::Root::Flash && std::find(watched.begin(), watched.end(), path.name) == watched.end())
            watched.push_back(path.name);
    });
    return watched;
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    lithtech::Profile gameProfile = lithtech::Load(dir + L"\\profiles", exe);
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    const bool aiming = gameProfile.ads.has_value();
    const bool light = gameProfile.light.has_value();
    bool head = gameProfile.head.has_value();
    const bool collision = gameProfile.collision.enabled, zoom = gameProfile.zoom.enabled;
    const std::string adsOff = uht::profile::AdsOff(gameProfile, "no profile says when the sights are up");
    // Before any detour: the HUD movie's reader is detoured ahead of the view
    // hook, and a dev build's input detours before discovery.
    cameraunlock::hooks::InitializeHooksOrThrow();
#ifdef UHT_DEV_INPUT
    // First, so a rig can drive the game through its menus and loading screens
    // while discovery waits for the game code.
    dev::StartIsolatedInputIfAsked(dir);
#endif

    const Discovered discovered = Discover(head, light);
    const lithtech::Interfaces& found = discovered.found;
    const std::vector<lithtech::Module>& modules = discovered.modules;
    const lithtech::Module& exeModule = modules.back();

    std::optional<std::string> reticleClass, reticleClip;
    if (gameProfile.reticle && gameProfile.reticle->Flash()) reticleClip = gameProfile.reticle->clip;
    else if (gameProfile.reticle) reticleClass = gameProfile.reticle->className;
    else log::Line("reticle: the profile names no crosshair; the game's crosshair stays where it draws it");
    const std::optional<lithtech::FlashMovie> flashMovie = gameProfile.flash;
    const std::vector<std::string> watched = FlashValuesRead(gameProfile);

    // F.E.A.R. 2's model interface is checked at discovery and needed for the head alone.
    std::optional<std::string> headOff;
    if (head && found.generation == lithtech::lt::Generation::Fear2 && !found.model) {
        headOff = found.modelRefused + ", so the character's head is not turned";
        gameProfile.head.reset();
        head = false;
    }
    g_engine.emplace(found.client, found.renderer, found.generation, found.fear, found.model);
    g_trackers = std::make_unique<view::Trackers>(config);
    const std::vector<lithtech::Module> gameModules(modules.begin(), modules.end() - 1);
    // The HUD movie's values are in place before the view hook can ask for them.
    if (flashMovie) lithtech::flash::Install(gameModules, flashMovie->movieGlobal, reticleClip, watched);
    if (reticleClip && flashMovie) feature::On("crosshair");
    else if (reticleClip) hold::Missing("crosshair", "the profile's crosshair is a clip of the HUD movie, and it names no [flash] movie");
    lithtech::view::Install(*g_engine, exeModule, gameModules, g_trackers->Of(0), config, std::move(gameProfile));
    if (reticleClass) lithtech::reticle::Install(gameModules, *reticleClass);
    if (head) feature::On("head");
    else if (headOff) feature::Off("head", *headOff);
    else feature::Off("head", "no profile names the body's head and neck nodes");
    if (!reticleClass && !reticleClip) feature::Off("crosshair", "no profile names the game's crosshair");
    if (light && lithtech::carried::LightRefused()) feature::Off("light-follow", *lithtech::carried::LightRefused());
    else if (light) feature::On("light-follow");
    else feature::Off("light-follow", "no profile names a carried light");
    if (collision) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    if (zoom) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (aiming) feature::On("ads");
    else feature::Off("ads", adsOff);
    hotkeys::Register(config, *g_trackers, aiming);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
