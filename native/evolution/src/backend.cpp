// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "hud.h"
#include "player.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::evolution {
namespace {

namespace hooks = cameraunlock::hooks;
namespace log = cameraunlock::logging;
namespace code = ::uht::lionhead::code;

std::unique_ptr<uht::view::Trackers> g_trackers;

void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    log::Line("game: found the player avatar's class (vtable %p), its reticle byte (+0x%X), its posture (+0x%X), its health (+0x%X) and its "
              "player's handle (+0x%X)",
              reinterpret_cast<void*>(f.player.avatarVtable), static_cast<unsigned>(f.player.reticleShown), static_cast<unsigned>(f.player.posture),
              static_cast<unsigned>(f.player.health), static_cast<unsigned>(f.player.playerHandle));
    if (f.player.humanPlayerVtable)
        log::Line("game: found the human player's class (vtable %p) and its IsLocal byte (+0x%X)", reinterpret_cast<void*>(f.player.humanPlayerVtable),
                  static_cast<unsigned>(f.player.isLocal));
    else
        log::Line("game: the local human player is not found (%s); with two avatars with a player the pose is held", f.localMissing.c_str());
    if (f.player.zoomBit) log::Line("game: found the posture's zoom bit (0x%X)", f.player.zoomBit);
    else log::Line("game: the posture's zoom bit is not found (%s); the sights are not read", f.zoomMissing.c_str());
    if (f.hud)
        log::Line("game: found the Flash instance's class (vtable %p), its SetVariable (%p) and its GetVariable (%p), which call its player "
                  "(+0x%X) at +0x%X and +0x%X, and its stage scale (+0x%X, +0x%X) and screen size (+0x%X, +0x%X)",
                  reinterpret_cast<void*>(f.hud->flashVtable), reinterpret_cast<void*>(f.hud->setNumber), reinterpret_cast<void*>(f.hud->getVariable),
                  static_cast<unsigned>(f.hud->player), static_cast<unsigned>(f.hud->playerSetNumber),
                  static_cast<unsigned>(f.hud->playerGetVariable), static_cast<unsigned>(f.hud->scaleX), static_cast<unsigned>(f.hud->scaleY),
                  static_cast<unsigned>(f.hud->width), static_cast<unsigned>(f.hud->height));
    else log::Line("game: the HUD's Flash instance is not found (%s)", f.hudMissing.c_str());
    log::Line("game: found the camera's class (vtable %p), its update (%p), its transform handler (%p) and its matrix update (%p), its place "
              "(+0x%X), world matrix (+0x%X), view (+0x%X), axes (+0x%X), FOV (+0x%X) and aspect (+0x%X) in %llu ms",
              reinterpret_cast<void*>(c.cameraVtable), reinterpret_cast<void*>(c.update), reinterpret_cast<void*>(c.transformed),
              reinterpret_cast<void*>(c.viewProjection), static_cast<unsigned>(c.entityPosition), static_cast<unsigned>(c.entityWorld),
              static_cast<unsigned>(c.cameraView), static_cast<unsigned>(c.cameraAxes), static_cast<unsigned>(c.cameraFov), static_cast<unsigned>(c.cameraAspect), GetTickCount64() - started);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the Evolution backend does not turn the player's model's head");
    absent("light-follow", "the Evolution backend moves no light");
    if (found::Get().player.zoomBit) feature::On("ads");
    else feature::Off("ads", "the posture's zoom bit is not found in the game's code");
    feature::Off("first-person", "the game is played in first person");
    feature::Off("lean-collision", "the Evolution backend has no world query");
    if (found::Get().hud) feature::On("crosshair");
    feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    const uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    // A part that cannot be installed leaves none of the others hooked: a posed
    // camera with no toggle key would be worse than the game's own.
    if (!found::Get().hud) uht::hold::Missing("crosshair", "the HUD's Flash instance, which the reticle is moved through, is not found in the game's code");
    try {
        view::Install(*g_trackers, config, gameProfile, uht::view::LeanQuery{});
        hotkeys::Register(config, *g_trackers, true);
    } catch (...) {
        if (const auto s = hooks::HookManager::Instance().DisableAllHooks(); s != hooks::HookStatus::Ok)
            log::Line("backend: the hooks could not all be taken off: %s", hooks::HookStatusToString(s));
        throw;
    }
    if (found::Get().hud) hud::Start();
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    player::Start();
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::evolution
