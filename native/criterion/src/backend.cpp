// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "backend.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "cull.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "feature_log.h"
#include "game_image.h"
#include "gates.h"
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::criterion {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

// The feature lines: what the game has, and why it goes without the rest.
void LogFeatures(const profile::Profile& prof) {
    feature::Off("head", "the driver is never drawn: the car is the player's body");
    feature::Off("crosshair", "a car has no crosshair and nothing is aimed");
    feature::Off("light-follow", "the driver carries no light; the headlamps are the car's");
    feature::Off("lean-collision", "the backend has no world query, so a lean is held only by the tracker's position limits");
    if (prof.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    feature::Off("ads", uht::profile::AdsOff(prof, "a car has no sights"));
    const auto absent = prof.absent.find("first-person");
    feature::Off("first-person", absent != prof.absent.end() ? absent->second : "the Criterion backend has no first person view of its own");
    if (const std::string unfound = gates::Unfound(); !unfound.empty()) feature::Off("gates", "the pose is held for the whole session: " + unfound);
    else if (gates::AnyHolds()) feature::On("gates");
    else feature::Off("gates", "the profile names no [gates] value that holds the pose");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile prof = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(prof);
    defaults.cutscenesOff = "the Criterion backend reads no [[gate]] of a profile's, so nothing tells a cutscene apart";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) {
        uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
        log::Line("yaw: %s for this game (its profile)", *prof.worldSpaceYaw ? "world" : "camera-local");
    }
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    // Everything the profile names is found before the first hook goes in.
    // What is not found turns off only what needs it: a gate value that holds the pose
    // holds it for good (gates::Install), and a [cull] function leaves the game's culling as it is.
    std::optional<cull::Found> culled;
    std::string unculled;
    if (!prof.gateValues.empty() || prof.cull) {
        // One copy of the game's image serves every recipe, and is let go before the hooks go in.
        const game_image::Image image = game_image::Copy();
        gates::Install(prof, image.runs);
        if (prof.cull) {
            try {
                culled = cull::Find(*prof.cull, image.runs);
            } catch (const std::runtime_error& e) {
                unculled = e.what();
            }
        }
    }
    view::Install(*g_trackers, prof);
    if (culled) cull::Install(*prof.cull, *culled);
    else if (prof.cull)
        log::Line("cull: off, so the game culls against its own view and what only the head sees may be missing: %s", unculled.c_str());
    else log::Line("cull: the profile has no [cull], so the game culls against its own view and what only the head sees may be missing");
    hotkeys::Register(config, *g_trackers, false);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    LogFeatures(prof);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::criterion
