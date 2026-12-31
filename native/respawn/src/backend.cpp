// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#include "dev_voice.h"
#endif
#include "discovery.h"
#include "eyes.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "paths.h"
#include "profile.h"
#include "stereo/stereo_settings.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::respawn {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

// Injected at launch, the backend can be in before the game has loaded them.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kPollEvery = std::chrono::milliseconds(250);

HMODULE WaitForModule(const wchar_t* name) {
    const auto started = std::chrono::steady_clock::now();
    while (true) {
        if (const HMODULE m = GetModuleHandleW(name)) return m;
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("the game did not load " + uht::profile::Narrow(name) + " within 3 minutes");
        std::this_thread::sleep_for(kPollEvery);
    }
}

// The engine's IVEngineClient, by the interface name Titanfall 2's engine.dll
// registers it under.
void* EngineClient(HMODULE engine) {
    using CreateInterfaceFn = void*(__cdecl*)(const char*, int*);
    const auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(engine, "CreateInterface"));
    if (!create) throw std::runtime_error("engine.dll exports no CreateInterface");
    void* client = create("VEngineClient013", nullptr);
    if (!client) throw std::runtime_error("engine.dll has no VEngineClient013");
    return client;
}

std::wstring ExeName() {
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    return exe.substr(exe.find_last_of(L"\\/") + 1);
}

// The game's profile, refused while a module it names is loaded.
profile::Profile LoadProfile(const std::wstring& dir) {
    profile::Profile prof = profile::Load(dir + L"\\profiles", ExeName());
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    for (const std::string& m : prof.refuseModules)
        if (GetModuleHandleA(m.c_str())) throw std::runtime_error(m + " is loaded in the game, and the profile refuses it");
    return prof;
}

Config LoadConfig(const std::wstring& dir, const profile::Profile& prof) {
    GameDefaults defaults = uht::profile::Defaults(prof);
    defaults.cutscenesOff = "the Respawn backend gates by level and pause only, so nothing tells a scripted scene from play";
    return config::Load(dir, defaults);
}

RenderFound DiscoverCamera(const Image& client) {
    const RenderFound r = FindRender(client);
    log::Line("discovery: CViewRender::Render %s, RenderView %s, main view +0x%X; BuildRenderView %s from the updater %s; "
              "the setup's origin +0x%X, angles +0x%X, tan(fov/2) +0x%X, near plane +0x%X",
              Rva(client, r.render).c_str(), Rva(client, r.renderView).c_str(), r.mainView, Rva(client, r.buildRenderView).c_str(),
              Rva(client, r.updater).c_str(), r.origin, r.angles, r.tanFov, r.nearPlane);
    return r;
}

// Fills setup.cockpit.
void DiscoverCockpit(const Image& client, view::Setup& setup) {
    try {
        setup.cockpit = FindCockpit(client, setup.render);
        log::Line("discovery: the Titan cockpit's placement is the setup's origin +0x%X and angles +0x%X; it turns with the head",
                  setup.cockpit->origin, setup.cockpit->angles);
    } catch (const std::exception& e) {
        log::Line("discovery: no cockpit placement, so a turned head looks round the inside of the Titan's cockpit: %s", e.what());
    }
}

// Fills setup.crosshair, or returns why there is none.
std::string DiscoverCrosshair(const Image& client, view::Setup& setup) {
    try {
        setup.crosshair = FindCrosshair(client, setup.render.renderView);
        const CrosshairFound& c = *setup.crosshair;
        log::Line("discovery: crosshair submitter %s, filler %s; instance block +0x%X, size +0x%X; block origin +0x%X",
                  Rva(client, c.submitter).c_str(), Rva(client, c.filler).c_str(), c.transform, c.size, c.blockOrigin);
    } catch (const std::exception& e) {
        log::Line("discovery: no crosshair: %s", e.what());
        return e.what();
    }
    return {};
}

// Fills setup.aimTrace once there is a crosshair to place by it.
void DiscoverAimTrace(const Image& client, const profile::Profile& prof, view::Setup& setup) {
    if (!setup.crosshair) return;
    try {
        setup.aimTrace = FindAimTrace(client);
        const AimTraceFound& t = *setup.aimTrace;
        log::Line("discovery: EngineTraceClient004 kept at %s, trace %s (read off TraceLine %s: mask 0x%X, endpos +0x%X, fraction +0x%X); "
                  "the crosshair goes on what the aim hits",
                  Rva(client, t.engineTrace).c_str(), Rva(client, t.wrapper).c_str(), Rva(client, t.traceLine).c_str(), t.mask, t.endpos,
                  t.fraction);
    } catch (const std::exception& e) {
        log::Line("discovery: no aim trace, so the crosshair is placed %.0f m along the aim: %s", prof.reticle.distanceCm / 100.0, e.what());
        return;
    }
    try {
        setup.shotTrace = FindShotTrace(client, *setup.aimTrace);
        log::Line("discovery: a trace that leaves the player out %s, stopped by what stops a shot (mask 0x%X)",
                  Rva(client, setup.shotTrace->function).c_str(), setup.shotTrace->mask);
    } catch (const std::exception& e) {
        log::Line("discovery: the aim goes through people to the wall behind them, and VR's eyes stay at the game's camera: %s", e.what());
    }
}

// Fills setup.viewPlayer.
void DiscoverPlayer(const Image& client, view::Setup& setup) {
    try {
        const Va getter = FindViewPlayer(client);
        setup.viewPlayer = reinterpret_cast<view::ViewPlayerFn>(getter);
        log::Line("discovery: the live player comes from %s", Rva(client, getter).c_str());
    } catch (const std::exception& e) {
        log::Line("discovery: the player is the one the crosshair was last drawn for, and VR's eyes stay at the game's camera: %s", e.what());
    }
}

// Fills setup.worldToScreen.
void DiscoverMarkers(const Image& client, view::Setup& setup) {
    try {
        setup.worldToScreen = FindWorldToScreen(client, setup.render.vtable);
        log::Line("discovery: WorldToScreen %s (the matrix through CViewRender +0x%X); world-pinned HUD marks follow the posed view",
                  Rva(client, setup.worldToScreen->function).c_str(), setup.worldToScreen->getterSlot);
    } catch (const std::exception& e) {
        log::Line("discovery: no WorldToScreen, so world-pinned HUD marks stay where the clean view puts them: %s", e.what());
    }
}

// Fills setup.aimingField, or returns why the sights are not read.
std::string DiscoverAds(const Image& client, const profile::Profile& prof, const std::string& noCrosshair, view::Setup& setup) {
    if (!prof.ads) return uht::profile::AdsOff(prof, "the profile names no [ads] aiming variable");
    if (!setup.crosshair) return "the sights are read off the player the crosshair is drawn for, and the crosshair was not found: " + noCrosshair;
    const char* const name = prof.ads->aiming.front().c_str();
    try {
        setup.aimingField = FindNetvar(client, name);
        log::Line("discovery: %s at player +0x%X", name, *setup.aimingField);
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

void DiscoverEngine(HMODULE module, const Image& engine, view::Setup& setup, std::chrono::steady_clock::time_point started) {
    setup.engineClient = EngineClient(module);
    const EngineFound e = FindEngine(engine, *static_cast<const Va*>(setup.engineClient));
    setup.getLevelName = reinterpret_cast<view::GetLevelNameFn>(e.getLevelName);
    setup.isPaused = reinterpret_cast<view::IsPausedFn>(e.isPaused);
    log::Line("discovery: IVEngineClient GetLevelName %s, IsPaused %s; complete in %lld ms", Rva(engine, e.getLevelName).c_str(),
              Rva(engine, e.isPaused).c_str(),
              static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()));
}

// 3D and VR, or why there is neither. Fills setup.eyes.
std::string DiscoverEyes(const Image& client, const Image& engine, view::Setup& setup, eyes::Found& found) {
    if (!setup.crosshair) return "the crosshair was not found, which would be drawn for each eye";
    try {
        found.client = FindEyes(client, setup.render, *setup.crosshair);
        found.elements = FindElements(engine);
        found.materials = FindMaterials(Image(reinterpret_cast<std::uintptr_t>(WaitForModule(L"materialsystem_dx11.dll"))));
    } catch (const std::exception& e) {
        return e.what();
    }
    setup.eyes = found.client;
    try {
        const std::uint32_t disabled = FindNetvar(client, "m_weaponDisabled"), observer = FindNetvar(client, "m_iObserverMode");
        setup.weaponDisabledField = disabled;
        setup.observerModeField = observer;
        log::Line("discovery: the weapon is taken away by the player's +0x%X and the camera watches by +0x%X; VR has no aim mark then", disabled, observer);
    } catch (const std::exception& e) {
        log::Line("discovery: VR's aim mark stays up in scenes where the game takes its crosshair away: %s", e.what());
    }
    try {
        setup.isTitanSlot = FindIsTitan(client);
        log::Line("discovery: a player is asked whether it is a Titan through +0x%X of its vtable", *setup.isTitanSlot);
    } catch (const std::exception& e) {
        log::Line("discovery: VR's eyes stay at the game's camera, below a grown man's: %s", e.what());
    }
    try {
        // The first of what the game keeps of it is the handle.
        setup.viewEntityField = FindNetvar(client, "m_animViewEntity");
        setup.duckStateField = FindNetvar(client, "m_duckState");
        log::Line("discovery: a scripted scene's camera is told by the player's +0x%X and a crouch by +0x%X", *setup.viewEntityField, *setup.duckStateField);
    } catch (const std::exception& e) {
        log::Line("discovery: VR's eyes stay at the game's camera, below a grown man's: %s", e.what());
    }
    const EyesFound& e = found.client;
    log::Line("discovery: for two eyes, the views are made ready by %s, the jobs begun by %s, the HUD's layers %s, the hint %s, anti-aliasing %s, exposure %s, "
              "%zu views of their own; a call is queued through +0x%X of the context",
              Rva(client, e.prepare).c_str(), Rva(client, e.beginJobs).c_str(), Rva(client, e.hudElements).c_str(), Rva(client, e.hint).c_str(),
              Rva(client, e.antiAliasing).c_str(), Rva(client, e.exposure).c_str(), e.ownViews.size(), found.materials.queued);
    return {};
}

void StartTrackers(const Config& config, const profile::Profile& prof) {
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
}

void LogFeatures(const profile::Profile& prof, const view::Setup& setup, const std::string& noAds) {
    feature::On("gates");
    if (setup.crosshair) feature::On("crosshair");
    if (noAds.empty()) feature::On("ads");
    else feature::Off("ads", noAds);
    if (prof.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("lean-collision", "only a lean in VR is stopped by walls; one on the screen is held by the tracker's position limits");
    feature::Off("head", prof.headAbsent.empty() ? std::string("the backend does not turn the character's head") : prof.headAbsent);
    feature::Off("light-follow", prof.lightAbsent.empty() ? std::string("the backend follows no light") : prof.lightAbsent);
    feature::Off("first-person", prof.firstPersonAbsent.empty() ? std::string("the backend has no first person view") : prof.firstPersonAbsent);
}

}  // namespace

void RunBackend(HMODULE self) {
#ifdef UHT_DEV_INPUT
    dev::KeepVoiceOff();
#endif
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const profile::Profile prof = LoadProfile(dir);
    const Config config = LoadConfig(dir, prof);

    const HMODULE clientModule = WaitForModule(L"client.dll");
    const HMODULE engineModule = WaitForModule(L"engine.dll");
    const Image client(reinterpret_cast<std::uintptr_t>(clientModule)), engine(reinterpret_cast<std::uintptr_t>(engineModule));
    const auto started = std::chrono::steady_clock::now();
    view::Setup setup;
    setup.render = DiscoverCamera(client);
    DiscoverCockpit(client, setup);
    const std::string noCrosshair = DiscoverCrosshair(client, setup);
    DiscoverAimTrace(client, prof, setup);
    DiscoverPlayer(client, setup);
    DiscoverMarkers(client, setup);
    const std::string noAds = DiscoverAds(client, prof, noCrosshair, setup);
    eyes::Found found;
    const std::string noEyes = DiscoverEyes(client, engine, setup, found);
    DiscoverEngine(engineModule, engine, setup, started);

    if (!noCrosshair.empty()) uht::hold::Missing("crosshair", "the crosshair was not found: " + noCrosshair);
    StartTrackers(config, prof);
    view::Install(setup, prof, g_trackers->Of(0));
    log::Line("view: BuildRenderView detoured; the pose goes into the main view's setup for that call only");

    LogFeatures(prof, setup, noAds);
    if (noEyes.empty()) {
        eyes::Install(setup.render, found, {&view::BuildAgain}, stereo::SettingsFile(paths::ForModule(self)));
        feature::On("stereo");
    } else {
        feature::Off("stereo", noEyes);
    }
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, noAds.empty());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::respawn
