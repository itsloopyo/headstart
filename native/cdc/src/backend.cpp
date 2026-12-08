// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <cwchar>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "reticle.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::cdc {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

void Report(const char* what, const std::string& why, bool found) {
    if (found) log::Line("game: found %s", what);
    else log::Line("game: no %s: %s", what, why.c_str());
}

void SetupLean(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.player.value) feature::Off("lean-collision", "the player was not found, and the trace would stop on the player's own body: " + f.player.why);
    else if (!f.hit.value) feature::Off("lean-collision", "the trace's hit record was not found, so a hit cannot be read: " + f.hit.why);
    else {
        setup.collisionRadiusCm = p.collision.radiusCm;
        setup.lean = lean::Query(f.trace, *f.hit.value, *f.player.value, p.collision.radiusCm);
        feature::On("lean-collision");
    }
}

void SetupSights(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!f.sights.value) feature::Off("ads", uht::profile::AdsOff(p, "the player's sight state was not found: " + f.sights.why));
    else if (!f.player.value) feature::Off("ads", uht::profile::AdsOff(p, "the player was not found: " + f.player.why));
    else {
        setup.sights = f.sights.value;
        feature::On("ads");
    }
}

void SetupCrosshair(const found::Found& f) {
    if (!f.reticle.value) uht::hold::Missing("crosshair", "the crosshair's movie was not found: " + f.reticle.why);
    else if (!f.frame.value) uht::hold::Missing("crosshair", "the frame's aspect, which the aim is projected with, was not found: " + f.frame.why);
    else {
        reticle::Install(*f.reticle.value, f.trace);
        uht::hold::Installed("crosshair");
    }
}

BOOL CALLBACK OwnWindow(HWND window, LPARAM found) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    // The launcher's settings dialog is the game's own window too, and may load either renderer to list adapters.
    wchar_t cls[16] = {};
    GetClassNameW(window, cls, 16);
    if (std::wcscmp(cls, L"#32770") == 0) return TRUE;
    *reinterpret_cast<bool*>(found) = true;
    return FALSE;
}

// Human Revolution draws with Direct3D 9 when its DirectX 11 option is off. The
// marker's overlay reads a DXGI renderer off a Present, but a Direct3D 9 one has
// to be named: once the game shows a window, d3d9.dll loaded and d3d11.dll not.
void NameRenderer() {
    constexpr auto kWait = std::chrono::minutes(3);
    constexpr auto kPollEvery = std::chrono::milliseconds(250);
    const auto started = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - started < kWait) {
        bool window = false;
        EnumWindows(&OwnWindow, reinterpret_cast<LPARAM>(&window));
        const bool d3d9 = GetModuleHandleW(L"d3d9.dll") != nullptr, d3d11 = GetModuleHandleW(L"d3d11.dll") != nullptr;
        if (window && d3d11) {
            log::Line("renderer: d3d11.dll is loaded");
            return;
        }
        if (window && d3d9) {
            uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9 (d3d9.dll is loaded, d3d11.dll is not)");
            return;
        }
        std::this_thread::sleep_for(kPollEvery);
    }
    log::Line("renderer: the game showed no window with d3d9.dll or d3d11.dll loaded within 3 minutes; the free look marker is read off a DXGI Present");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const obscure::code::Code code(obscure::code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    const found::Found f = found::Discover(code);
    log::Line("game: found the camera manager's update (%p) and %zu reads of the drawn view in %llu ms", reinterpret_cast<void*>(f.camera.update),
              f.camera.renderReads.size(), GetTickCount64() - started);
    Report("the frame's aspect and near plane", f.frame.why, f.frame.value.has_value());
    Report("the player", f.player.why, f.player.value.has_value());
    Report("the trace's hit record", f.hit.why, f.hit.value.has_value());
    Report("the crosshair's movie", f.reticle.why, f.reticle.value.has_value());
    Report("the player's sight state", f.sights.why, f.sights.value.has_value());
    log::Line("game: %.2f world units to the metre", f.trace.unitsPerMetre);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the cdc backend holds the pose whenever the game's camera is not the player camera, which cannot tell a cutscene from another "
        "scripted camera";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.camera = f.camera;
    setup.frame = f.frame.value;
    setup.unitsPerMetre = f.trace.unitsPerMetre;
    setup.player = f.player.value;
    if (!f.frame.value) log::Line("view: the head's turn is not scaled for zoom and the lean's standoff is not kept past the near plane: %s", f.frame.why.c_str());
    SetupLean(f, gameProfile, setup);
    SetupSights(f, gameProfile, setup);
    if (const auto it = gameProfile.absent.find("light-follow"); it != gameProfile.absent.end()) feature::Off("light-follow", it->second);
    else feature::Off("light-follow", "the cdc backend moves no light, and the profile names none the game has");
    uht::hold::Require("crosshair");
    view::Install(*g_trackers, config, gameProfile, setup);
    SetupCrosshair(f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, setup.sights.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
    if (f.reticle.value && f.frame.value) NameRenderer();
}

}  // namespace uht::cdc
