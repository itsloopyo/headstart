// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_marker_overlay.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "feature_log.h"
#include "frame_hook.h"
#include "hotkeys.h"
#include "profile.h"
#include "script_state.h"
#include "trackers.h"
#include "view_discovery.h"

namespace uht::asura {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

std::unique_ptr<uht::view::Trackers> g_trackers;

// Injected at launch, the backend can be in before the game has set up its
// renderer, and Sniper Elite V2 Remastered's discovery runs once the game has
// started: both wait for the renderer's DLL.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kPollEvery = std::chrono::milliseconds(250);

std::wstring ExeName() {
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    return exe.substr(exe.find_last_of(L"\\/") + 1);
}

BOOL CALLBACK OwnWindow(HWND window, LPARAM found) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    *reinterpret_cast<bool*>(found) = true;
    return FALSE;
}

bool HasWindow() {
    bool found = false;
    EnumWindows(&OwnWindow, reinterpret_cast<LPARAM>(&found));
    return found;
}

// Waits for the game's own code to have run (a window of its own shown) and its renderer to be loaded,
// and tells the marker which renderer it is: Direct3D 9 for a game that loads
// d3d9.dll and not d3d11.dll (Aliens vs. Predator's AvP.exe), else the overlay
// reads it off a DXGI Present.
void WaitForRenderer() {
    const auto started = std::chrono::steady_clock::now();
    while (true) {
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("the game showed no window and loaded neither d3d9.dll nor d3d11.dll within 3 minutes");
        if (!HasWindow()) {
            std::this_thread::sleep_for(kPollEvery);
            continue;
        }
        const bool d3d9 = GetModuleHandleW(L"d3d9.dll") != nullptr, d3d11 = GetModuleHandleW(L"d3d11.dll") != nullptr;
        if (d3d11) {
            log::Line("renderer: d3d11.dll is loaded");
            return;
        }
        if (d3d9) {
            uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9 (d3d9.dll is loaded, d3d11.dll is not)");
            return;
        }
        std::this_thread::sleep_for(kPollEvery);
    }
}

profile::Profile LoadProfile(const std::wstring& dir) {
    profile::Profile prof = profile::Load(dir + L"\\profiles", ExeName());
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    if (prof.pvpGatesLifted) log::Line("profile: %zu gates marked pvp lifted, as the game has no anti-cheat", prof.pvpGatesLifted);
    return prof;
}

void Resolve(const Image& image, const profile::Path& p, frame_hook::Setup& setup) {
    if (setup.paths.count(p.text)) return;
    if (p.kind == profile::Path::Kind::Fn && setup.codeStays)
        throw std::runtime_error("the profile reads " + p.text +
                                 ", and a fn: path hooks the game's script answer call, and this game's code is left unchanged");
    const state::Source s = state::Resolve(image, p);
    if (p.kind == profile::Path::Kind::Fn) state::PrepareAnswers(image, s.at);
    log::Line("script: %s at %s", p.text.c_str(), source::Hex(s.at).c_str());
    setup.paths.emplace(p.text, s);
}

void ResolvePaths(const Image& image, frame_hook::Setup& setup) {
    const profile::Profile& prof = setup.profile;
    for (const auto& g : prof.gates) {
        Resolve(image, g.path, setup);
        for (const profile::Path& p : g.unless) Resolve(image, p, setup);
        for (const profile::Path& p : g.unlessAny) Resolve(image, p, setup);
    }
    if (prof.ads)
        for (const profile::Path& p : prof.ads->aiming) Resolve(image, p, setup);
    if (prof.reticle && prof.reticle->hide) Resolve(image, *prof.reticle->hide, setup);
    if (prof.motionBlur) Resolve(image, *prof.motionBlur, setup);
}

void LogFeatures(const profile::Profile& prof) {
    feature::On("gates");
    if (prof.reticle) feature::On("crosshair");
    else feature::Off("crosshair", prof.crosshair.empty() ? std::string("the profile names no [reticle]") : prof.crosshair);
    if (prof.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(prof, "the profile names no [ads] aiming variable"));
    if (prof.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("lean-collision", "the Asura backend does not trace the world yet, so a lean is held only by the tracker's position limits");
    feature::Off("head", prof.headAbsent.empty() ? std::string("the Asura backend does not turn the character's head yet") : prof.headAbsent);
    feature::Off("light-follow", prof.lightAbsent.empty() ? std::string("the Asura backend follows no light yet") : prof.lightAbsent);
    feature::Off("first-person",
                 prof.firstPersonAbsent.empty() ? std::string("the Asura backend has no first person view yet") : prof.firstPersonAbsent);
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    frame_hook::Setup setup;
    setup.profile = LoadProfile(dir);
    GameDefaults defaults = uht::profile::Defaults(setup.profile);
    const Config config = config::Load(dir, defaults);

    // Before WaitForRenderer: for a Direct3D 9 game it starts the overlay's
    // install thread, whose MH_CreateHook calls all fail while MinHook is not
    // initialised.
    hooks::InitializeHooksOrThrow();
    WaitForRenderer();
    static const Image image(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto started = std::chrono::steady_clock::now();
    setup.image = &image;
    setup.view = view::FindView(image);
    // An exe holding this text is Aliens vs. Predator, whose code the backend
    // leaves unchanged: its frame is reached by debug register breakpoints.
    // Just Cause 2 exited at a title or a save load with one set; AvP_DX11.exe
    // loaded its autosave 7 times out of 7 with these in (rig runs 2026-11-26).
    setup.codeStays = image.String("This file contains strips") != 0;
    if (setup.codeStays)
        log::Line("discovery: Aliens vs. Predator's code is left as it is; the frame is reached by debug register breakpoints");
    log::Line("discovery: view pointer %s, main view %s, rotation setter %s (rotation through %d), rotation at +0x%X",
              source::Hex(setup.view.pointer).c_str(), source::Hex(setup.view.mainView).c_str(), source::Hex(setup.view.setRotation).c_str(),
              setup.view.rotationArg, setup.view.rotation);
    if (setup.view.position) log::Line("discovery: the view keeps its position at +0x%X", *setup.view.position);
    else log::Line("discovery: no lean: the view's position was not found, so the head turns the view and does not move it: %s",
                   setup.view.positionWhy.c_str());

    ResolvePaths(image, setup);
    log::Line("discovery: complete in %lld ms",
              static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()));

    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (setup.profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*setup.profile.worldSpaceYaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    const profile::Profile prof = setup.profile;
    const bool codeStays = setup.codeStays;
    frame_hook::Install(std::move(setup), g_trackers->Of(0));
    frame_hook::WaitForPresent(std::chrono::seconds(60));
    log::Line("view: the rotation setter is %s and Present is watched; the frame is split at the view's first publish and Present",
              codeStays ? "under a breakpoint" : "detoured");
    LogFeatures(prof);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, prof.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::asura
