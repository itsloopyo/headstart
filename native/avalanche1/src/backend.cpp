// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/diagnostics/crash_handler.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include <cameraunlock/memory/pe_image.h>
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif

namespace uht::avalanche1 {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

// Why first person cannot be drawn, or nothing when it can.
std::string FirstPersonMissing(const found::Found& f, const profile::Profile& p) {
    if (!p.firstPerson) return "the profile has no [first_person]";
    if (!f.player.value) return "the player was not found: " + f.player.why;
    if (!f.head.value) return "Rico's head bone was not found: " + f.head.why;
    if (!f.follow.value) return "the camera that follows the player on foot was not found, so a vehicle could not take the view back: " + f.follow.why;
    if (!f.skin.value) return "the skinning palette's build was not found, so Rico's head could not be hidden from the eye: " + f.skin.why;
    if (!f.health.value) return "the character's health was not found, so death could not take the view back: " + f.health.why;
    return {};
}

void LogFeatures(const found::Found& f, const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("gates", "not built: the pose is held only while the game draws from another camera than its main one; death, menus and cutscenes drawn from the main camera are not read");
    feature::Off("crosshair", "not built: the backend does not move the HUD's aim mark with the head");
    feature::Off("ads", uht::profile::AdsOff(p, "not built: the sniper scope's state is not read, so the aim mode does nothing"));
    if (const std::string missing = FirstPersonMissing(f, p); !missing.empty()) feature::Off("first-person", missing);
    else feature::On("first-person");
    feature::Off("head", "not built: the game's look-at has not been found");
    feature::Off("lean-collision", "not built: the game's world ray cast has not been found, so a lean can go through walls");
    feature::Off("light-follow", "Rico carries no light: JustCause.exe names no flashlight, torch, headlamp or lantern");
}

}  // namespace

void RunBackend(HMODULE self) {
    ::cameraunlock::diagnostics::InstallCrashHandler();
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    game::Init(base);
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::uint32_t>(base));
    const found::Found f = found::Discover(image);
    log::Line("game: found the camera's update (+0x%X, vtable slot +0x%X; transform +0x%X, fov +0x%X) and its manager ([+0x%X], main camera +0x%X, "
              "current +0x%X) in %llu ms",
              f.camera.update, f.camera.slot, f.camera.transform, f.camera.fov, f.manager.instance, f.manager.main, f.manager.current,
              GetTickCount64() - started);
    if (const auto& p = f.player.value) log::Line("game: the player's character at [[[+0x%X] +0x%X] +0x%X]", p->game, p->player, p->character);
    else log::Line("game: the player was not found: %s", f.player.why.c_str());
    if (const auto& h = f.head.value)
        log::Line("game: the character's model +0x%X, world matrix +0x%X; the model's head bone +0x%X, bone matrices +0x%X", h->model, h->world, h->head,
                  h->matrices);
    else log::Line("game: the head bone was not found: %s", f.head.why.c_str());
    if (const auto& k = f.skin.value)
        log::Line("game: the skinning palette's build +0x%X (skeleton +0x%X, palette +0x%X, bones %u bytes, parent +0x%X)", k->build, k->skeleton, k->palette,
                  k->stride, k->parent);
    if (const auto& w = f.follow.value) log::Line("game: the camera system [+0x%X], its mode +0x%X is %u on foot", w->system, w->mode, w->onFoot);
    else log::Line("game: the camera system was not found: %s", f.follow.why.c_str());
    if (const auto& h = f.health.value) log::Line("game: the character's health +0x%X", h->health);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff = "not built: cutscenes are not read; one drawn from another camera than the main one holds the pose with the camera gate";
    const std::string firstPersonMissing = FirstPersonMissing(f, gameProfile);
    defaults.firstPerson = firstPersonMissing.empty();
    if (defaults.firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    profile::Profile drawn = gameProfile;
    if (!defaults.firstPerson) drawn.firstPerson.reset();
    view::Install(*g_trackers, config, drawn, setup);
    LogFeatures(f, gameProfile);
#ifdef UHT_DEV_INPUT
    // The rig's isolated input detours through MinHook, which the backend starts
    // itself only when first person hooks the palette's build.
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false, defaults.firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::avalanche1
