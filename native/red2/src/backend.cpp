// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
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
#include "dev_input.h"
#endif

namespace uht::red2 {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T>
void Report(const char* what, const found::Part<T>& part) {
    if (part.value) log::Line("game: found %s", what);
    else log::Line("game: no %s: %s", what, part.why.c_str());
}

void LogFeatures(const found::Found& f, const profile::Profile& p, bool leanOn) {
    if (leanOn) feature::On("lean-collision");
    else if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns the wall check off, so a lean can go through walls");
    else feature::Off("lean-collision", "the game's static trace was not found: " + f.trace.why);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (!f.player.value) feature::Off("first-person", "the player was not found: " + f.player.why);
    else if (!f.head.value) feature::Off("first-person", "the head bone's reads were not found: " + f.head.why);
    else feature::On("first-person");
    feature::Off("crosshair", p.crosshair.empty() ? std::string("the profile does not say how the game aims") : p.crosshair);
    feature::Off("ads", uht::profile::AdsOff(p, "the profile does not say what the game lacks"));
    if (!f.player.value) feature::Off("head", "the player was not found: " + f.player.why);
    else if (!f.head.value) feature::Off("head", "the head bone's reads were not found: " + f.head.why);
    else if (!f.lookAt.value) feature::Off("head", "the game's look-at was not found: " + f.lookAt.why);
    else feature::On("head");
    feature::Off("light-follow", "the Witcher 2 backend does not turn a carried light with the head yet");
    if (f.player.value) feature::On("gates");
    else
        feature::Off("gates", "only menus, loads, fades, cutscenes, dialogues and scripted cameras hold the view; the player was not found, so "
                              "death, meditation and the minigames do not: " + f.player.why);
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    game::Init(base);
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::uint32_t>(base));
    const cameraunlock::memory::pe::Rtti rtti(image);
    const found::Found f = found::Discover(image, rtti);
    log::Line("game: %zu classes with RTTI; found the camera calculation (+0x%X) and the gates in %llu ms", rtti.Count(), f.view.calc,
              GetTickCount64() - started);
    Report("the player", f.player);
    Report("the head bone's reads", f.head);
    Report("the static trace", f.trace);
    Report("the look-at", f.lookAt);
    Report("the walk's goal setters", f.walk);
    Report("the player's components", f.hide);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the Witcher 2 backend holds the pose while the game plays a cutscene or a dialogue, while a static camera is on and whenever the "
        "camera drawn is not the one the game is played from";
    const bool firstPerson = gameProfile.firstPerson && f.player.value && f.head.value;
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    // On once every hook is in, so a hook that fails to go in leaves the view clean rather than posed with
    // no hotkeys.
    uht::view::SetTrackingEnabled(false);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    const bool leanOn = gameProfile.collision.enabled && f.trace.value;
    if (leanOn) {
        setup.collisionRadiusCm = gameProfile.collision.radiusCm;
        setup.lean = lean::Query(*f.trace.value, gameProfile.collision.radiusCm);
    }
    profile::Profile drawn = gameProfile;
    if (!firstPerson) drawn.firstPerson.reset();
    view::Install(*g_trackers, config, drawn, setup);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    LogFeatures(f, gameProfile, leanOn);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::red2
