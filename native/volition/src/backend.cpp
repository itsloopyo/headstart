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
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::volition {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

Found Find() {
    const auto started = GetTickCount64();
    const Image image(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    Found f = Discover(image);
    const auto rva = [&](Va va) { return source::Hex(va - image.Base()); };
    std::string setups;
    for (Va s : f.scene.setups) setups += (setups.empty() ? "+" : ", +") + rva(s);
    log::Line("game: found the camera's position (+%s), rows (+%s, 0x%X apart) and FOV (+%s), the HUD's reticle update (+%s) with its offsets (+%s, +%s) and y converter (+%s), and the "
              "view setups (%s), in %llu ms",
              rva(f.camera.position).c_str(), rva(f.camera.right).c_str(), f.camera.rowBytes, rva(f.camera.fov).c_str(), rva(f.reticle.update).c_str(), rva(f.reticle.offsetX).c_str(), rva(f.reticle.offsetY).c_str(),
              rva(f.reticle.convertY).c_str(), setups.c_str(), GetTickCount64() - started);
    log::Line("game: found the cutscene player's state (+%s) with its playing (+%s) and exiting (+%s) checks, the local player (+%s) and the "
              "dead check (+%s)",
              rva(f.play.cutsceneState).c_str(), rva(f.play.cutscenePlaying).c_str(), rva(f.play.cutsceneExiting).c_str(),
              rva(f.play.localPlayer).c_str(), rva(f.play.characterDead).c_str());
    return f;
}

void ReportFeatures(const profile::Profile& p) {
    feature::On("crosshair");
    feature::On("gates");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    if (p.adsAbsent.empty()) feature::On("ads");
    else feature::Off("ads", p.adsAbsent);
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the Volition backend does not turn the player's model's head");
    absent("light-follow", "the Volition backend moves no light");
    feature::Off("lean-collision", "the Volition backend does not trace the world, so a lean is held only by the tracker's position limits");
    feature::Off("first-person", "the Volition backend has no first person view");
}

}  // namespace

void RunBackend(HMODULE self) {
    const Found found = Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the Volition backend holds the pose in cutscenes by the game's own cutscene checks, and its pause gate (the HUD not being "
        "updated) may hold it there too, so tracking in cutscenes is not offered";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*g_trackers, config, gameProfile, found);
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, true);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::volition
