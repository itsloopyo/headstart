// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "cull.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::stormworks {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

found::Image LoadedImage(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return {reinterpret_cast<const std::uint8_t*>(base), nt->OptionalHeader.SizeOfImage};
}

void ReportFeatures(const profile::Profile& p) {
    // The crosshair's line is logged once the GL calls are hooked (view.cpp Present).
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    feature::Off("lean-collision",
                 "the Stormworks backend has no world query: the game's own ray cast against its physics world has not been found, so a lean "
                 "goes through walls");
    feature::Off("head", "the Stormworks backend does not turn the character's head: where the game poses its skeleton has not been found");
    feature::Off("light-follow", "the Stormworks backend moves no light: where the game aims the held flashlight's beam has not been found");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile names no sights the game has"));
    feature::Off("first-person",
                 "the game has its own first person camera; its third person camera, which has a FOV setting of its own, gets the pose about "
                 "its own eye");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::string why;
    const std::optional<found::FrustumBuilder> frustum = found::FindFrustumBuilder(LoadedImage(base), why);
    if (!frustum) throw std::runtime_error(why + "; without it the game culls to the un-turned view and the edge the head turns to is left empty");
    const found::CameraFields& c = frustum->camera;
    log::Line("game: found the frustum builder (+%X), reading the camera's position +%X, forward +%X, up +%X, right +%X, near +%X, far +%X and "
              "FOV +%X, in %llu ms",
              frustum->rva, c.position, c.forward, c.up, c.right, c.nearClip, c.farClip, c.fov, GetTickCount64() - started);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff = "the Stormworks backend holds the pose on the main menu's camera, under the game's cursor and in online sessions, none of them a cutscene";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    auto& hm = cameraunlock::hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    const bool watchSession = uht::profile::PvpGatesHold(gameProfile.anticheat);
    if (!watchSession) log::Line("session: the profile records no anti-cheat, so online sessions are tracked like single player");
    // A part that cannot be installed leaves none of the others hooked: a posed
    // camera with no toggle key would be worse than the game's own.
    try {
        cull::Install(base, *frustum);
        view::Install(*g_trackers, config, gameProfile, watchSession);
        hotkeys::Register(config, *g_trackers, false);
    } catch (...) {
        if (const auto s = hm.DisableAllHooks(); s != cameraunlock::hooks::HookStatus::Ok)
            log::Line("backend: the hooks could not all be taken off: %s", cameraunlock::hooks::HookStatusToString(s));
        throw;
    }
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    log::Line("backend: running, tracking %s; the GL calls are hooked at the game's next present", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::stormworks
