// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "code.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::arx {
namespace {

namespace log = cameraunlock::logging;
namespace code = ::uht::lionhead::code;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T>
void LogPart(const char* what, const found::Part<T>& part) {
    if (part.value) log::Line("game: found %s", what);
    else log::Line("game: did not find %s: %s", what, part.why.c_str());
}

// Every address the backend uses, read from the game's own code. Without the
// core there is no camera, and without the controls flag or the cinematic
// bars' flag there is a gate missing; each throws.
void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    log::Line("game: found the player's camera (%p), the player's angles (%p), the active camera's setter (%p), the frame's render (%p) and the "
              "other view flag (%p) in %llu ms",
              reinterpret_cast<void*>(c.camera), reinterpret_cast<void*>(c.playerAngles), reinterpret_cast<void*>(c.activate),
              reinterpret_cast<void*>(c.render), reinterpret_cast<void*>(c.otherView), GetTickCount64() - started);
    log::Line("game: the camera keeps its eye at +0x%X, its focal at +0x%X, its angles at +0x%X, its screen centre at +0x%X and its far "
              "plane at +0x%X",
              c.layout.eye, c.layout.focal, c.layout.angles, c.layout.centre, c.layout.depth);
    LogPart("the controls flag and the player's panels (the scripted scene and panel gates)", f.controls);
    LogPart("the cinematic bars' flag (the cinematic gate)", f.cinemascope);
    LogPart("the crosshair's draw", f.crosshair);
    LogPart("the mouse look pick", f.pick);
    LogPart("the level's polygons", f.level);
    LogPart("the objects near the player", f.objects);
    if (const auto& x = f.controls.value)
        log::Line("game: the book's, the whole inventory's, a note's and the stealing window's flags are 0x%X", x->panels);
    if (const auto& x = f.level.value)
        log::Line("game: a polygon's type at +0x%X, quad flag 0x%X, see-through 0x%X, passable 0x%X", x->polygons.type, x->polygons.quad,
                  x->polygons.seeThrough, x->polygons.passable);
    if (const auto& x = f.objects.value)
        log::Line("game: a listed object's number at +0x%X of its entry, its flags at +0x%X (character 0x%X, fixed 0x%X, "
                  "no collision 0x%X), a face's type at +0x%X (hidden 0x%X)",
                  x->layout.number, x->layout.flags, x->layout.character, x->layout.fixed, x->layout.noCollisions, x->layout.faceType,
                  x->layout.hidden);
    if (!f.controls.value)
        throw std::runtime_error("without the controls flag and the player's panels the pose would stay on in scripted scenes, on death and over the "
                                 "book and the inventory: " + f.controls.why);
    if (!f.cinemascope.value) throw std::runtime_error("without the cinematic bars' flag the pose would stay on in cinematics: " + f.cinemascope.why);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.level.value) feature::Off("lean-collision", "the level's polygons were not found: " + f.level.why);
    else {
        feature::On("lean-collision");
        if (!f.objects.value) log::Line("game: lean collision meets the level's walls only, not the objects: %s", f.objects.why.c_str());
    }
    if (const std::string why = view::CrosshairOff(); why.empty()) feature::On("crosshair");
    else if (p.crosshair.rfind("backend:", 0) != 0) feature::Off("crosshair", why);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the Arx backend does not turn the player's model's head");
    absent("light-follow", "the Arx backend moves no light");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile names no sights the game has"));
    feature::Off("first-person", "the game is played in first person");
}

}  // namespace

void RunBackend(HMODULE self) {
    Find();
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff =
        "the Arx backend's holds (the cinematic bars, the game taking the player's controls, its panels and other cameras) are not "
        "offered to CutsceneTracking: the controls hold covers death as well as scripted scenes, and lifting the bars' hold alone is "
        "unchecked";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    const found::Found& f = found::Get();
    uht::view::LeanQuery leanQuery;
    if (gameProfile.collision.enabled && f.level.value) leanQuery = lean::Query(*f.level.value, f.objects.value ? &*f.objects.value : nullptr, gameProfile.collision.radiusCm);
    view::Install(*g_trackers, config, gameProfile, leanQuery);
    ReportFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::arx
