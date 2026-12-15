// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "first_person.h"
#ifdef UHT_DEV_INPUT
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "light.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::frostbite {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

found::Found Find(std::uintptr_t module) {
    const auto started = GetTickCount64();
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + dos->e_lfanew);
    const found::Image image(reinterpret_cast<const std::uint8_t*>(module), nt->OptionalHeader.SizeOfImage, module);
    const found::Found f = found::Discover(image);
    log::Line("game: found the view setup (+%s), called by the queue loop at +%s with blocks of %u bytes, each block's second transform "
              "checked at +%s (%u calls to the setup in all, only the queue loop's posed); the description's vertical FOV at +%s (setter +%s); the game "
              "clock at +%s; in %llu ms",
              found::Hex(f.setupView).c_str(), found::Hex(f.queueCall).c_str(), f.blockBytes, found::Hex(f.secondTransform).c_str(), f.setupCallers,
              found::Hex(f.descFovY).c_str(),
              found::Hex(f.fovSetter).c_str(), found::Hex(f.clock).c_str(), GetTickCount64() - started);
    return f;
}

void ReportFeatures(const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    const auto off = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    feature::Off("crosshair", "the Frostbite backend does not move a HUD crosshair yet; whether Dead Space draws one while aiming, beside the gun's laser sight, is not yet known");
    feature::Off("lean-collision", "the Frostbite backend has no wall check yet, so a lean can go into walls");
    feature::Off("ads", uht::profile::AdsOff(p, "the Frostbite backend does not read when the aim button is held yet"));
    off("head", "the Frostbite backend does not turn the character's head yet");
    // On once the hook is in, which waits for the game to make its light manager (light.cpp Hook).
    if (light::Installed()) feature::Off("light-follow", "the game has not made its light manager yet");
    else if (p.absent.count("light-follow")) off("light-follow", "");
    if (!p.firstPerson) off("first-person", "the profile has no [first_person]");
    else if (fp::Installed()) feature::On("first-person");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const found::Found f = Find(module);
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exe.find_last_of(L"\\/");
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(slash + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.firstPerson = gameProfile.firstPerson.has_value();
    if (gameProfile.firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    defaults.cutscenesOff = "the Frostbite backend holds the pose only while the game clock is stopped, and cannot tell a cutscene";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
    const found::Image image(reinterpret_cast<const std::uint8_t*>(module), nt->OptionalHeader.SizeOfImage, module);
    if (gameProfile.firstPerson) {
        // First person is the profile's addition: when the game's code does not read as expected it stays off and
        // says why, and the head pose still runs.
        try {
            const found::Player player = found::DiscoverPlayer(image);
            log::Line("game: found the first player's character (context +%s, manager +%s, find +%s, character +%s) and the head bone "
                      "getter +%s on the animatable's +%s (class +%s, its super at +%s)",
                      found::Hex(player.context).c_str(), found::Hex(player.players).c_str(), found::Hex(player.findPlayer).c_str(),
                      found::Hex(player.character).c_str(), found::Hex(player.bone).c_str(), found::Hex(player.boneBase).c_str(),
                      found::Hex(player.animatable).c_str(), found::Hex(player.super).c_str());
            std::optional<found::Fades> fades;
            try {
                fades = found::DiscoverFades(image);
                log::Line("game: found the camera fades' branches to opaque at +%s (chimera opacity) and +%s (camera opacity decorator)",
                          found::Hex(fades->chimera).c_str(), found::Hex(fades->decorator).c_str());
            } catch (const std::exception& e) {
                log::Line("first person: the game's camera fades were not found, so the player may fade from the eye's view: %s", e.what());
            }
            const found::QueueLoop loop = found::DiscoverQueueLoop(image, f.queueCall);
            log::Line("game: found the loop that queues the views (+%s, called at +%s), which is handed the frame's times",
                      found::Hex(loop.start).c_str(), found::Hex(loop.call).c_str());
            const std::uint32_t tickCount = found::DiscoverTickCount(image);
            log::Line("game: found the count of the simulation's ticks at +%s", found::Hex(tickCount).c_str());
            view::WatchTimes(module, loop);
            fp::Install(module, nt->OptionalHeader.SizeOfImage, player, tickCount, fades, *gameProfile.firstPerson);
        } catch (const std::exception& e) {
            log::Line("first person: off, the game's code does not read as the backend expects: %s", e.what());
            feature::Off("first-person", std::string("what first person reads was not found in the game's code: ") + e.what());
        }
    }
    if (!gameProfile.absent.count("light-follow")) {
        // When the game's code does not read as expected the light stays the game's and the log says why, and the head
        // pose still runs.
        try {
            const found::LightSetter setter = found::DiscoverLightSetter(image);
            log::Line("game: found the light manager at +%s, its transform setter in slot +%s", found::Hex(setter.manager).c_str(),
                      found::Hex(setter.slot).c_str());
            light::Install(module, nt->OptionalHeader.SizeOfImage, setter);
        } catch (const std::exception& e) {
            log::Line("light: off, the game's code does not read as the backend expects: %s", e.what());
            feature::Off("light-follow", std::string("the game's light manager was not found in its code: ") + e.what());
        }
    }
    std::optional<found::Planes> planes;
    try {
        planes = found::DiscoverPlanes(image, f.setupView);
        log::Line("game: found the view's near and far planes at +%s and +%s of the description", found::Hex(planes->descNear).c_str(),
                  found::Hex(planes->descFar).c_str());
    } catch (const std::exception& e) {
        log::Line("view: the planes the view is drawn with are not logged: %s", e.what());
    }
    view::Install(module, f, planes, *g_trackers, config, gameProfile);
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    // The light's hook may have started MinHook already, from a job thread, which this accepts.
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false, fp::Installed() ? std::function<void()>(&fp::Toggle) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::frostbite
