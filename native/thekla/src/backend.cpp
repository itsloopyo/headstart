// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "lean.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::thekla {
namespace {

namespace log = cameraunlock::logging;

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
    const cameraunlock::memory::ProcessMemory mem;
    const cameraunlock::memory::LoadedModule module(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    found::Found f = found::Discover(mem, module.Map(), module);
    const found::Core& c = f.core;
    log::Line("game: found the camera (%p, %p), the simulation (%p), the camera setup (%p), the render camera's refresh (%p) and the "
              "render camera (%p) in %llu ms",
              reinterpret_cast<void*>(c.eye), reinterpret_cast<void*>(c.orientation), reinterpret_cast<void*>(c.simulate),
              reinterpret_cast<void*>(c.setup), reinterpret_cast<void*>(c.refresh), reinterpret_cast<void*>(c.renderCamera),
              GetTickCount64() - started);
    LogPart("the FOV (zoom compensation)", f.fov);
    LogPart("the HUD's reticle, 2D cursor and focus circle draws", f.hud);
    LogPart("the engine's ray (the reticle's aim while leaning and the lean's walls)", f.ray);
    LogPart("Ansel's photo mode session (the photo mode gate)", f.photo);
    LogPart("the camera's mode (the flythrough gate)", f.camera);
    LogPart("the player's body's update (the head bone's turn)", f.head);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.ray.value) feature::Off("lean-collision", "the engine's ray was not found: " + f.ray.why);
    else feature::On("lean-collision");
    if (view::CrosshairOff().empty()) feature::On("crosshair");
    if (!p.zoom.enabled) feature::Off("zoom", "the profile turns zoom off");
    else if (!f.fov.value) feature::Off("zoom", "the FOV was not found: " + f.fov.why);
    else feature::On("zoom");
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    if (f.head.value) feature::On("head");
    else feature::Off("head", "the player's body's update was not found: " + f.head.why);
    absent("light-follow", "the Thekla backend moves no light");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile names no sights the game has"));
    feature::Off("first-person", "the game is played in first person");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    const found::Found& f = found::Get();
    defaults.cutscenesOff =
        f.camera.value ? "the Thekla backend always holds the pose while the flythrough camera flies the view, with no setting to keep it on"
                       : "the camera's mode was not found, so nothing holds the pose while the flythrough camera flies the view: " +
                             f.camera.why;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    uht::view::LeanQuery leanQuery;
    if (gameProfile.collision.enabled && f.ray.value) leanQuery = lean::Query(*f.ray.value, gameProfile.collision.radiusCm);
    view::Install(*g_trackers, config, gameProfile, leanQuery);
    ReportFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::thekla
