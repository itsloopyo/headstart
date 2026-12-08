// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::decima {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;
std::unique_ptr<cameraunlock::memory::pe::Image> g_image;

void LogFeatures(const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::On("gates");
    feature::On("ads");
    feature::Off("crosshair", "not built: the game's aim reticle (its DSUIReticleHUDLogic HUD) is not moved with the head");
    feature::On("first-person");
    feature::Off("head", "not built: Sam's head bone has not been looked for");
    feature::Off("lean-collision", "not built: no world trace of the game's has been looked for, so a lean can go through walls");
    feature::Off("light-follow", "not built: no light Sam carries has been looked for");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());

    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    game::Init(base);
    g_image = std::make_unique<cameraunlock::memory::pe::Image>(reinterpret_cast<const std::uint8_t*>(base), base);
    const found::Found f = found::Discover(*g_image);
    log::Line("game: found the camera's render copy (vtable +0x%X, sync +0x%X, update +0x%X (frame +0x%X); entity +0x%X, transform +0x%X, fov +0x%X, zoom +0x%X), "
              "Entity::Orientation +0x%X (a WorldTransform as the backend reads it) and its components +0x%X (count +0x%X, items +0x%X), the player's script functions and the subjective camera's force flag (+0x%X) in %llu ms",
              f.rep.vtable, f.rep.sync, f.rep.update, f.rep.frame, f.rep.entity, f.rep.transform, f.rep.fov, f.rep.zoom, f.entityTransform, f.entityComponents,
              f.componentArray.count, f.componentArray.items, f.subjective.flags, GetTickCount64() - started);

    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.firstPerson = true;
    defaults.cutscenesOff = "the Decima backend holds the pose whenever the camera on top of the player's camera stack is not the player's third-person camera; that a cutscene's camera is such a camera is read from its class and was not seen";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    setup.image = g_image.get();
    view::Install(*g_trackers, config, gameProfile, setup);
    LogFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, true, &view::ToggleFirstPerson);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::decima
