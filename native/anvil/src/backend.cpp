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

namespace uht::anvil {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;
std::unique_ptr<cameraunlock::memory::pe::Image> g_image;

void LogFeatures(const profile::Profile& p, const found::Found& f) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::On("gates");
    feature::Off("ads", "not built: the game's aim state has not been looked for, so the pose is the same with a firearm aimed");
    feature::Off("crosshair", "not built: the game's aim reticle is not moved with the head");
    feature::Off("first-person", "not built: the view is the game's own third-person camera");
    feature::Off("head", "not built: the character's head bone has not been looked for");
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns it off");
    else if (!f.ray.value) feature::Off("lean-collision", ("the game's ray cast was not found, so a lean can go through walls: " + f.ray.why).c_str());
    else feature::On("lean-collision");
    feature::Off("light-follow", "not built: no light the character carries has been looked for");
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
    const found::Camera& c = f.camera;
    log::Line("game: found the camera manager (global +0x%X, cameras +0x%X, count +0x%X), the publish (+0x%X) and the camera's own function it calls (vtable "
              "+0x%X; position +0x%X, rotation +0x%X, field of view +0x%X, entity +0x%X) and the menu test (%u places; manager global +0x%X, stack +0x%X, "
              "counts +0x%X +0x%X +0x%X +0x%X +0x%X, byte +0x%X) in %llu ms",
              c.manager, c.cameras, c.count, c.publish, c.fx, c.position, c.rotation, c.fov, c.entity, f.menu.sites, f.menu.manager, f.menu.stack,
              f.menu.counts[0], f.menu.counts[1], f.menu.counts[2], f.menu.counts[3], f.menu.counts[4], f.menu.flag, GetTickCount64() - started);
    if (f.frustum.value) log::Line("game: found the frustum builder (after its planes +0x%X, the planes 0x%X below rcx)", f.frustum.value->afterPlanes, f.frustum.value->planesBelowRcx);
    else log::Line("game: the frustum builder was not found, so what a head turn brings into view may be missing from the picture: %s", f.frustum.why.c_str());
    if (f.ray.value) {
        const found::Ray& r = *f.ray.value;
        log::Line("game: found the ray cast (+0x%X; query made at +0x%X, flags +0x%X = 0x%llX, hits +0x%X of 0x%X bytes, freed at +0x%X; world +0x%X of the entity)",
                  r.cast, r.construct, r.flags, static_cast<unsigned long long>(r.shotFlags), r.results, r.resultStride, r.destroy, r.world);
    }

    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff = "the AnvilNext backend has no hold for cutscenes: how the game tells a cutscene's camera from the player's has not been looked for";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    setup.image = g_image.get();
    view::Install(*g_trackers, config, gameProfile, setup);
    LogFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::anvil
