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

namespace uht::dark {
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
// core there is no camera, and without the player's mode, or the cursor's flag
// in a game that has the cursor, there is a gate missing; each throws.
void Find() {
    const auto started = GetTickCount64();
    const code::Code code(code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    log::Line("game: found the player's camera (%p), the player's object (%p), the world render (%p) and the FOV scale (%p) in %llu ms",
              reinterpret_cast<void*>(c.playerCamera), reinterpret_cast<void*>(c.playerObject), reinterpret_cast<void*>(c.renderFrame),
              reinterpret_cast<void*>(c.zoomScale), GetTickCount64() - started);
    log::Line("game: the camera keeps its mode at +0x%X (%d while it rides its object), zoom at +0x%X, eye at +0x%X, angles at +0x%X and "
              "object at +0x%X",
              c.camera.mode, c.camera.attached, c.camera.zoom, c.camera.eye, c.camera.angles, c.camera.object);
    LogPart("the cell lookup", f.cell);
    if (f.cell.value)
        log::Line("game: a location keeps its point at +0x%X, its cell at +0x%X and the cell to try first at +0x%X", f.cell.value->point,
                  f.cell.value->cell, f.cell.value->hint);
    LogPart("the player's mode (the death gate)", f.mode);
    if (f.mode.value) log::Line("game: the player's mode is at +0x%X, and %d is dead", f.mode.value->offset, f.mode.value->dead);
    LogPart("the interface cursor's flag (the inventory gate)", f.cursor);
    LogPart("the crosshair's overlay", f.crosshair);
    LogPart("the frob pick's screen point", f.pick);
    if (!f.mode.value) throw std::runtime_error("without the player's mode the pose would stay on while the player is dead: " + f.mode.why);
    if (f.hasCursorCommand && !f.cursor.value)
        throw std::runtime_error("without the interface cursor's flag the pose would stay on over the inventory and the other panels: " +
                                 f.cursor.why);
    found::Install(std::move(f));
}

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.cell.value) feature::Off("lean-collision", "the cell lookup was not found: " + f.cell.why);
    else feature::On("lean-collision");
    if (const std::string why = view::CrosshairOff(); why.empty()) feature::On("crosshair");
    else if (f.crosshair.lacks || p.crosshair.rfind("backend:", 0) != 0) feature::Off("crosshair", why);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the Dark Engine backend does not turn the player's model's head");
    absent("light-follow", "the Dark Engine backend moves no light");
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
        "the Dark Engine backend holds the pose whenever the view is a camera other than the player's, which cannot tell a "
        "scripted camera from a remote one the player looks through";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    const found::Found& f = found::Get();
    uht::view::LeanQuery leanQuery;
    if (gameProfile.collision.enabled && f.cell.value) leanQuery = lean::Query(*f.cell.value, gameProfile.collision.radiusCm);
    view::Install(*g_trackers, config, gameProfile, leanQuery, exe.substr(0, slash));
    ReportFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::dark
