// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/diagnostics/crash_handler.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "crosshair.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif

namespace uht::avalanche2 {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T>
void Report(const char* what, const found::Part<T>& part) {
    if (part.value) log::Line("game: found %s", what);
    else log::Line("game: no %s: %s", what, part.why.c_str());
}

// The crosshair hook finds the HUD's crosshair through a debug-register
// breakpoint, and with that breakpoint set the game exited without a word in
// rig runs a1 and a11 while loading a save and in a7 at the title (2026-11-23/24),
// and never without it in seven runs. It stays out of shipped builds until it finds the crosshair some
// other way; a dev build puts it in when the rig asks.
bool CrosshairHookOn() {
#ifdef UHT_DEV_INPUT
    return GetEnvironmentVariableA("UHT_RIG_CROSSHAIR", nullptr, 0) > 0;
#else
    return false;
#endif
}

void LogFeatures(const found::Found& f, const profile::Profile& p, bool leanOn) {
    if (leanOn) feature::On("lean-collision");
    else if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns the wall check off, so a lean can go through walls");
    else feature::Off("lean-collision", "the game's ray cast was not found: " + f.ray.why);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (!f.player.value) feature::Off("first-person", "the player was not found: " + f.player.why);
    else if (!f.head.value) feature::Off("first-person", "the head bone was not found: " + f.head.why);
    else feature::On("first-person");
    if (!f.lookAt.value) feature::Off("head", "the character's look-at was not found: " + f.lookAt.why);
    else if (!f.player.value) feature::Off("head", "the player was not found: " + f.player.why);
    else if (!f.head.value) feature::Off("head", "the head bone the look-at aims from was not found: " + f.head.why);
    else feature::On("head");
    if (!CrosshairHookOn()) feature::Off("crosshair", "the crosshair hook made the game exit in testing, so it is off and the crosshair stays at the screen centre");
    else if (f.crosshair.value) feature::On("crosshair");
    if (f.sights.value) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "the sniper scope's state was not found, so the aim mode does nothing: " + f.sights.why));
    feature::Off("light-follow", "Rico carries no light: JustCause2.exe names no flashlight, torch or headlamp");
    if (!f.gates.value) feature::Off("gates", "the cutscene and health reads were not found, so only menus and loads (which draw no world) hold the view: " + f.gates.why);
    else if (!f.player.value) feature::Off("gates", "cutscenes, menus and loads hold the view; the player was not found, so death does not: " + f.player.why);
    else feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    ::cameraunlock::diagnostics::InstallCrashHandler();
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    game::Init(base);
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::uint32_t>(base));
    const cameraunlock::memory::pe::Rtti rtti(image);
    const found::Found f = found::Discover(image, rtti);
    log::Line("game: %zu classes with RTTI; found the camera's update (+0x%X) and its manager in %llu ms", rtti.Count(), f.camera.update,
              GetTickCount64() - started);
    Report("the player", f.player);
    Report("the player's head bone", f.head);
    Report("the ray cast", f.ray);
    Report("the cutscene and health reads", f.gates);
    Report("the character's head look-at", f.lookAt);
    Report("the on-foot update and the skeleton first person turns the body in", f.body);
    Report("the HUD's crosshair and the game's projection", f.crosshair);
    Report("the sniper scope's state", f.sights);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    if (f.gates.value) defaults.cutscenesOff = "the Avalanche Engine 2 backend holds the pose while the game counts a cutscene playing";
    const bool firstPerson = gameProfile.firstPerson && f.player.value && f.head.value;
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    const bool leanOn = gameProfile.collision.enabled && f.ray.value;
    if (leanOn) setup.lean = lean::Query(*f.ray.value, gameProfile.collision.radiusCm);
    profile::Profile drawn = gameProfile;
    if (!firstPerson) drawn.firstPerson.reset();
    // A part that cannot be installed leaves none of the others in: a posed
    // camera with no toggle key would be worse than the game's own.
    if (CrosshairHookOn() && !f.crosshair.value)
        uht::hold::Missing("crosshair", "the HUD's crosshair or the game's projection was not found: " + f.crosshair.why);
    try {
        if (f.crosshair.value && CrosshairHookOn()) crosshair::Install(*f.crosshair.value, *f.player.value, f.manager);
        view::Install(*g_trackers, config, drawn, setup);
        hotkeys::Register(config, *g_trackers, f.sights.value.has_value(), firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    } catch (...) {
        try {
            game::SwappedSlots().RestoreAll();
        } catch (const std::exception& e) {
            log::Line("backend: %s", e.what());
        }
        throw;
    }
    LogFeatures(f, gameProfile, leanOn);
#ifdef UHT_DEV_INPUT
    // The rig's isolated input detours through MinHook, which the shipped
    // backend does not use.
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::avalanche2
