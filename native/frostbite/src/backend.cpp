// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim.h"
#include "aim_hold.h"
#include "character_head.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "first_person.h"
#ifdef UHT_DEV_INPUT
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif
#include "game_state.h"
#include "hotkeys.h"
#include "hud.h"
#include "lean.h"
#include "light.h"
#include "player.h"
#include "profile.h"
#include "ray.h"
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
    // On once the hook is in, which waits for the game to make its light manager (light.cpp Hook).
    if (light::Installed()) feature::Off("light-follow", "the game has not made its light manager yet");
    else if (p.absent.count("light-follow")) off("light-follow", "");
    if (!p.firstPerson) off("first-person", "the profile has no [first_person]");
    else if (fp::Installed()) feature::On("first-person");
}

// The game's line cast, which the lean and the marks on the HUD ask, and the lean's wall check, or none and why.
uht::view::LeanQuery FindLean(std::uintptr_t module, const found::Image& image, const profile::Profile& p) {
    try {
        const found::Caster caster = found::DiscoverCaster(image);
        log::Line("game: found the line cast's table at +%s, the worlds at +%s and a world's query manager at +%s", found::Hex(caster.table).c_str(),
                  found::Hex(caster.worlds).c_str(), found::Hex(caster.manager).c_str());
        ray::Install(module, caster);
    } catch (const std::exception& e) {
        feature::Off("lean-collision", !p.collision.enabled ? "the profile turns it off"
                                                            : std::string("a lean can go into walls, because the game's line cast was not found in its code: ") + e.what());
        return {};
    }
    if (!p.collision.enabled) {
        feature::Off("lean-collision", "the profile turns it off");
        return {};
    }
    const uht::view::LeanQuery query = lean::Query(p.collision.radiusCm);
    feature::On("lean-collision");
    return query;
}

void FindHud(std::uintptr_t module, const found::Image& image, const found::Found& f) {
    try {
        const found::BlockDraw draw = found::DiscoverBlockDraw(image);
        const std::uint32_t shape = found::DiscoverShape(image, f);
        log::Line("game: found the function that draws the interface's blocks (+%s, a block's place at +%s) and the picture's shape at +%s of the description",
                  found::Hex(draw.draw).c_str(), found::Hex(draw.position).c_str(), found::Hex(shape).c_str());
        hud::Install(module, draw, shape);
        if (!ray::Installed())
            log::Line("crosshair: how far the shot goes is not known without the game's line cast, so the marks follow a turned head but not a lean");
        hold::Installed("crosshair");
    } catch (const std::exception& e) {
        hold::Missing("crosshair", std::string("the marks the game draws in the middle of the screen stay there as the head turns, because what draws them was "
                                               "not found in the game's code: ") + e.what());
    }
}

// Whether the player is alive, or nothing, said in the log.
std::optional<found::Alive> FindAlive(const found::Image& image) {
    try {
        const found::Alive alive = found::DiscoverAlive(image);
        log::Line("game: found whether a character is alive at +%s of its health's table, its health by +%s", found::Hex(alive.slot).c_str(),
                  found::Hex(alive.find).c_str());
        return alive;
    } catch (const std::exception& e) {
        log::Line("game: head tracking stays on after the player dies, because whether he is alive was not found in the game's code: %s", e.what());
        return std::nullopt;
    }
}

// Which inputs the player has, or nothing with `why`.
std::optional<found::Inputs> FindInputs(const found::Image& image, std::string& why) {
    try {
        const found::Inputs inputs = found::DiscoverInputs(image);
        log::Line("game: found the check of which inputs the player has at +%s", found::Hex(inputs.restricted).c_str());
        return inputs;
    } catch (const std::exception& e) {
        why = std::string("head tracking stays on in cutscenes, because whether the player can turn the camera was not found in the game's code: ") + e.what();
        return std::nullopt;
    }
}

void FindAim(const found::Image& image, const profile::Profile& p) {
    if (!p.adsAbsent.empty()) {
        feature::Off("ads", p.adsAbsent);
        return;
    }
    try {
        const found::Aim aim = found::DiscoverAim(image);
        log::Line("game: found the gun's state at +%s of the character, kept while +%s holds one", found::Hex(aim.state).c_str(), found::Hex(aim.held).c_str());
        aim::Install(aim);
        feature::On("ads");
    } catch (const std::exception& e) {
        feature::Off("ads", std::string("whether the gun is raised was not found in the game's code: ") + e.what());
    }
}

void FindHead(std::uintptr_t module, const found::Image& image, const found::Player& player, const profile::Profile& p) {
    if (const auto it = p.absent.find("head"); it != p.absent.end()) {
        feature::Off("head", it->second);
        return;
    }
    try {
        const found::Bones bones = found::DiscoverBones(image, player.bone);
        log::Line("game: found a finished pose's copy at +%s of an animatable's bones, made by +%s, with its turns at +%s and its skeleton at +%s",
                  found::Hex(bones.published).c_str(), found::Hex(bones.publish).c_str(), found::Hex(bones.locals).c_str(),
                  found::Hex(bones.skeleton).c_str());
        character_head::Install(module, bones);
        feature::On("head");
    } catch (const std::exception& e) {
        feature::Off("head", std::string("the character's head does not turn, because its bones were not found in the game's code: ") + e.what());
    }
}

void FindFirstPerson(std::uintptr_t module, const found::Image& image, const found::Found& f, const profile::FirstPerson& firstPerson) {
    try {
        std::optional<found::Fades> fades;
        try {
            fades = found::DiscoverFades(image);
            log::Line("game: found the camera fades' branches to opaque at +%s (chimera opacity) and +%s (camera opacity decorator)",
                      found::Hex(fades->chimera).c_str(), found::Hex(fades->decorator).c_str());
        } catch (const std::exception& e) {
            log::Line("first person: the game's camera fades were not found, so the player may fade from the eye's view: %s", e.what());
        }
        const found::QueueLoop loop = found::DiscoverQueueLoop(image, f.queueCall);
        log::Line("game: found the loop that queues the views (+%s, called at +%s), which is handed the frame's times", found::Hex(loop.start).c_str(),
                  found::Hex(loop.call).c_str());
        const std::uint32_t tickCount = found::DiscoverTickCount(image);
        log::Line("game: found the count of the simulation's ticks at +%s", found::Hex(tickCount).c_str());
        view::WatchTimes(module, loop);
        fp::Install(module, tickCount, fades, firstPerson);
    } catch (const std::exception& e) {
        log::Line("first person: off, the game's code does not read as the backend expects: %s", e.what());
        feature::Off("first-person", std::string("what first person reads was not found in the game's code: ") + e.what());
    }
}

// What reads the player's character: the aim state, the character's head and first person. Each is found by itself, so
// one that does not read as expected stays off and says why, and the rest still run.
void FindPlayersParts(std::uintptr_t module, std::size_t size, const found::Image& image, const found::Found& f, const profile::Profile& p,
                      const std::optional<found::Player>& playerFound, const std::string& whyNot, const std::optional<found::Inputs>& inputs) {
    if (!playerFound) {
        feature::Off("ads", uht::profile::AdsOff(p, whyNot));
        const auto head = p.absent.find("head");
        feature::Off("head", head != p.absent.end() ? head->second : whyNot);
        if (p.firstPerson) feature::Off("first-person", whyNot);
        log::Line("game: head tracking stays on after the player dies: %s", whyNot.c_str());
        return;
    }
    const found::Player& player = *playerFound;
    log::Line("game: found the first player's character (context +%s, manager +%s, find +%s, character +%s) and the head bone getter +%s on the "
              "animatable's +%s (class +%s, its super at +%s)",
              found::Hex(player.context).c_str(), found::Hex(player.players).c_str(), found::Hex(player.findPlayer).c_str(),
              found::Hex(player.character).c_str(), found::Hex(player.bone).c_str(), found::Hex(player.boneBase).c_str(),
              found::Hex(player.animatable).c_str(), found::Hex(player.super).c_str());
    player::Install(module, size, player);
    game_state::Install(module, size, FindAlive(image), inputs);
    FindAim(image, p);
    FindHead(module, image, player, p);
    if (p.firstPerson) FindFirstPerson(module, image, f, *p.firstPerson);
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
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
    const found::Image image(reinterpret_cast<const std::uint8_t*>(module), nt->OptionalHeader.SizeOfImage, module);
    std::optional<found::Player> player;
    std::string whyNoPlayer;
    try {
        player = found::DiscoverPlayer(image);
    } catch (const std::exception& e) {
        whyNoPlayer = std::string("the player's character was not found in the game's code: ") + e.what();
        defaults.cutscenesOff = "head tracking stays on in cutscenes, because " + whyNoPlayer;
    }
    const std::optional<found::Inputs> inputs = player ? FindInputs(image, defaults.cutscenesOff) : std::nullopt;
    defaults.cutscenes = inputs.has_value();
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    FindPlayersParts(module, nt->OptionalHeader.SizeOfImage, image, f, gameProfile, player, whyNoPlayer, inputs);
    const uht::view::LeanQuery lean = FindLean(module, image, gameProfile);
    FindHud(module, image, f);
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
    view::Install(module, f, planes, *g_trackers, config, gameProfile, lean);
    ReportFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    // The light's hook may have started MinHook already, from a job thread, which this accepts.
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, aim::Installed(), fp::Installed() ? std::function<void()>(&fp::Toggle) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::frostbite
