// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "camera.h"
#include "config.h"
#include "d3d.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "display_modes.h"
#include "feature_log.h"
#include "game_window.h"
#include "first_person.h"
#include "frame_rate.h"
#include "head_turn.h"
#include "hotkeys.h"
#include "post_fx.h"
#include "profile.h"
#include "scan.h"
#include "sweep.h"
#include "torch.h"
#include "trackers.h"

namespace uht::bondi {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

std::unique_ptr<uht::view::Trackers> g_trackers;

// Runs `start`, logging the feature on, or off with why it could not start.
// For the parts the game plays without: the camera's own throws through.
bool Try(const char* feature, const std::function<void()>& start) {
    try {
        start();
        return true;
    } catch (const std::exception& e) {
        feature::Off(feature, e.what());
        return false;
    }
}

uht::GameDefaults DefaultsOf(const profile::Profile& p, bool firstPerson) {
    uht::GameDefaults d = uht::profile::Defaults(p);
    d.firstPerson = firstPerson;
    d.frameRateUnlock = p.frameRate.present;
    d.cutscenesOff =
        "the Team Bondi backend holds the pose in every camera mode the player does not drive, cutscenes, scripted shots and the main menu "
        "alike, and does not yet tell a cutscene's camera from the others";
    return d;
}

const char* Absent(const profile::Profile& p, const char* name, const char* otherwise) {
    const auto it = p.absent.find(name);
    return it != p.absent.end() ? it->second.c_str() : otherwise;
}

void ReportFeatures(const profile::Profile& p, bool sweepFound) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!sweepFound) feature::Off("lean-collision", "the camera sweep was not found, so a lean can go through walls");
    else feature::On("lean-collision");
    if (camera::ReticleOff().empty()) feature::On("crosshair");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("ads", uht::profile::AdsOff(p, "the profile names no sights the game has"));
    feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    // Steam starts a LANoire.exe that only hands over to the Rockstar Games
    // Launcher and exits; the launcher then starts the game with this switch
    // (la-noire-headtracking src/dllmain.cpp:69-80).
    if (!std::strstr(GetCommandLineA(), "parentIsLauncher")) {
        log::Line("backend: this LANoire.exe was not started by the Rockstar Games Launcher, so it is the one that hands over to it; nothing to do");
        return;
    }
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    const profile::Profile& p = *new profile::Profile(profile::Load(dir + L"\\profiles", exe));
    log::Line("profile: %s (%s)", p.source.c_str(), p.name.c_str());

    hooks::InitializeHooksOrThrow();
    const scan::Image image = scan::Exe();

    // Before the config, so Settings offers FirstPersonKey only where it works.
    bool firstPerson = false;
    if (const auto it = p.absent.find("first-person"); it != p.absent.end()) feature::Off("first-person", it->second);
    else if ((firstPerson = Try("first-person", [&] { first_person::Start(image); }))) feature::On("first-person");
    const Config config = config::Load(dir, DefaultsOf(p, firstPerson));

    // Before the device hold, in the order la-noire-headtracking starts them
    // (src/dllmain.cpp:92-94). When the game builds its mode list is not measured.
    if (!p.displayModes) feature::Off("display-modes", "the profile leaves the game's display mode list as it is");
    else if (Try("display-modes", [&] { display_modes::Start(image); })) {
        feature::On("display-modes");
        if (GameWindow())
            log::Line("display: the game's window was up before HeadStart came in, so a mode list it built before then does not offer "
                      "the monitor shapes");
    }

    // The game's D3D11 device waits from here until the swap chain hooks are
    // in, whatever goes wrong in between.
    // The fit and the passes are optional, so a hold that fails costs only them.
    const bool wantsOwn = p.screenFit || p.post.present;
    struct Release {
        bool held;
        ~Release() {
            if (held) d3d::ReleaseDevices();
        }
    } release{wantsOwn};
    bool drawsOwn = false;
    std::string holdFailed;
    if (wantsOwn) {
        try {
            d3d::HoldDevices();
            drawsOwn = true;
        } catch (const std::exception& e) {
            d3d::ReleaseDevices();
            release.held = false;
            holdFailed = std::string("the game's device creation could not be held: ") + e.what();
            if (p.screenFit) feature::Off("screen-fit", holdFailed);
        }
    }

    camera::Find(image);
    bool sweepFound = true;
    try {
        sweep::Find(image);
    } catch (const std::exception& e) {
        sweepFound = false;
        log::Line("lean: the camera sweep was not found: %s", e.what());
    }

#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif

    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    camera::Install(*g_trackers, p, sweepFound);
    if (const auto it = p.absent.find("head"); it != p.absent.end()) feature::Off("head", it->second);
    else if (Try("head", [&] { head::Start(image); })) feature::On("head");
    if (const auto it = p.absent.find("light-follow"); it != p.absent.end()) feature::Off("light-follow", it->second);
    else if (Try("light-follow", [&] { torch::Start(image); })) feature::On("light-follow");

    bool presents = false;
    if (drawsOwn) presents = Try(p.screenFit ? "screen-fit" : "post", [&] { d3d::Start(p.screenFit); });
    if (!p.screenFit) feature::Off("screen-fit", "the profile does not fit the picture to the monitor");
    else if (presents) log::Line("fit: waiting for the game to ask for its swap chain's buffer");
    if (release.held) {
        d3d::ReleaseDevices();
        release.held = false;
    }

    if (!p.post.present) feature::Off("post", "the profile draws no passes of its own");
    else if (!holdFailed.empty()) feature::Off("post", holdFailed);
    else if (!presents) feature::Off("post", "the Present hook is not in, so the game's device context is never known");
    else if (Try("post", [&] { post_fx::Start(image, p.post); })) feature::On("post");

    if (!p.frameRate.present) {
        feature::Off("frame-rate", "the profile does not unlock the frame rate");
    } else if (Try("frame-rate", [&] { frame_rate::Start(image, p.frameRate.max); })) {
        frame_rate::Set(config.frame_rate_unlock);
        if (config.frame_rate_unlock) feature::On("frame-rate");
        else feature::Off("frame-rate", "FrameRateUnlock is off for this game, so it keeps its own 30 frames per second");
        config::Listen([](const Config& c) { frame_rate::Set(c.frame_rate_unlock); });
    }

    ReportFeatures(p, sweepFound);
    if (firstPerson) hotkeys::Register(config, *g_trackers, false, [] { first_person::Toggle(); });
    else hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::bondi
