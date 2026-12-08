// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "hud.h"
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::cathode {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

void Report(const char* what, const std::string& why, bool found) {
    if (found) log::Line("game: found %s", what);
    else log::Line("game: no %s: %s", what, why.c_str());
}

void ReportParts(const found::Found& f) {
    Report("the frame tasks", f.tasks.why, f.tasks.value.has_value());
    Report("the pause state", f.pause.why, f.pause.value.has_value());
    Report("the world raycast", f.raycast.why, f.raycast.value.has_value());
    Report("the HUD's overlays", f.hud.why, f.hud.value.has_value());
    Report("the camera's follow modifier", f.modifier.why, f.modifier.value.has_value());
}

void SetupLean(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.raycast.value) feature::Off("lean-collision", "the world raycast was not found: " + f.raycast.why);
    else {
        setup.lean = lean::Query(*f.raycast.value, found::Layer(*f.raycast.value, p.collisionLayer), p.collision.radiusCm);
        feature::On("lean-collision");
    }
}

void SetupCrosshair(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (p.reticleLayer.empty()) feature::Off("crosshair", "the profile names no [reticle]");
    else if (!f.raycast.value) uht::hold::Missing("crosshair", "the world raycast was not found, so where the shot lands is not known: " + f.raycast.why);
    else if (!f.hud.value) uht::hold::Missing("crosshair", "the HUD's overlays, or where they keep their movie and its viewport, were not found: " + f.hud.why);
    else if (p.hud.overlays.empty()) uht::hold::Missing("crosshair", "the profile names no [hud] overlays for its [reticle] to move");
    else {
        setup.aimLayer = found::Layer(*f.raycast.value, p.reticleLayer);
        setup.aimMetres = p.reticle.distanceCm / 100.0;
        setup.hud = true;
        hud::Init(*f.hud.value, p.hud);
        uht::hold::Installed("crosshair");
    }
}

void SetupModifier(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!p.modifier) {
        feature::Off("ads", uht::profile::AdsOff(p, "the profile names no [modifier], so when the sights are up is not known"));
        log::Line("view: no [modifier] in the profile, so the pose is not held off while the motion tracker is up");
        return;
    }
    if (!f.modifier.value) {
        std::string why = "the camera's follow modifier was not found, so when the sights are up is not known, the pose is not held off while the "
                          "motion tracker is up";
        if (!p.hud.whileAiming.empty()) why += " and the overlays shown while aiming do not follow the aim";
        feature::Off("ads", uht::profile::AdsOff(p, why));
        return;
    }
    setup.modifier = p.modifier;
    setup.modifierAt = *f.modifier.value;
    setup.rdata = f.image.rdata;
    if (p.modifier->aiming.empty()) feature::Off("ads", uht::profile::AdsOff(p, "the profile's [modifier] names no aiming values"));
    else feature::On("ads");
    log::Line("view: the player camera's follow modifier is read at +0x%X in the behavior %p finds; %zu values hold the pose off, %zu are the sights up",
              static_cast<unsigned>(f.modifier.value->requested), reinterpret_cast<void*>(f.modifier.value->find), p.modifier->gate.size(),
              p.modifier->aiming.size());
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const obscure::code::Code code(obscure::code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    const found::Found f = found::Discover(code);
    log::Line("game: found the camera publish (%p) in %llu ms", reinterpret_cast<void*>(f.publish.function), GetTickCount64() - started);
    ReportParts(f);
    if (!f.tasks.value)
        throw std::runtime_error("without the frame tasks the aim would follow the head, or the lights and shadows would flicker: " + f.tasks.why);
    if (!f.pause.value) throw std::runtime_error("without the pause state the pose would stay on in menus and loads: " + f.pause.why);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the Cathode backend holds the pose whenever the game's camera is not the player's own, which cannot tell a cutscene "
        "from another scripted camera";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.publish = f.publish;
    setup.tasks = *f.tasks.value;
    setup.pause = *f.pause.value;
    setup.raycast = f.raycast.value;
    SetupLean(f, gameProfile, setup);
    SetupCrosshair(f, gameProfile, setup);
    SetupModifier(f, gameProfile, setup);
    // ENTITY_MANAGER places the torch off the camera entity the head is on.
    feature::On("light-follow");
    view::Install(*g_trackers, config, gameProfile, setup);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::cathode
