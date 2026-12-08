// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"

namespace uht::nd {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

found::Found Find(std::uintptr_t module) {
    const auto started = GetTickCount64();
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + dos->e_lfanew);
    const found::Image image(reinterpret_cast<const std::uint8_t*>(module), nt->OptionalHeader.SizeOfImage, module);
    const found::Found f = found::Discover(image);
    const found::Layout& l = f.layout;
    log::Line("game: found PrepareRenderFrameJob (+%s), its copy of the render camera (+%s, called at +%s) into the frame (+%s), "
              "and the render camera's matrix update (+%s) in %llu ms",
              found::Hex(f.prepareJob).c_str(), found::Hex(f.copy).c_str(), found::Hex(f.copyCall).c_str(),
              found::Hex(f.frameCamera).c_str(), found::Hex(f.updateMatrices).c_str(), GetTickCount64() - started);
    log::Line("game: found the getter of last frame's render camera (+%s), read by the job %zu times, the camera's fields ending by +%s; "
              "the reticle's canvas place (+%s, (%g %g) * %g), called by %zu HUD functions",
              found::Hex(f.previousCamera).c_str(), f.previousCameraReturns.size(), found::Hex(f.cameraBytes).c_str(),
              found::Hex(f.reticle.canvas).c_str(), f.reticle.centreX, f.reticle.centreY, f.reticle.scale, f.reticle.hudReturns.size());
    log::Line("game: the render camera keeps its origin at +%s, its left, up and direction at +%s, +%s and +%s, its position at +%s "
              "and its projection at +%s; screen 0's position is at +%s",
              found::Hex(l.origin).c_str(), found::Hex(l.left).c_str(), found::Hex(l.up).c_str(), found::Hex(l.dir).c_str(),
              found::Hex(l.position).c_str(), found::Hex(l.projection).c_str(), found::Hex(f.globalPosition).c_str());
    const found::Cast& c = f.cast;
    log::Line("game: found the engine's collision cast job (%u bytes, table +%s, open +%s, kick +%s, wait +%s) and the camera's aim probe "
              "settings (+%s), opened with flags 0x%X for client %u; the player's getter (+%s)",
              c.bytes, found::Hex(c.vtable).c_str(), found::Hex(c.open).c_str(), found::Hex(c.kick).c_str(), found::Hex(c.wait).c_str(),
              found::Hex(c.settings).c_str(), c.openFlags, c.client, found::Hex(f.player).c_str());
    const found::Found::Flashlights& fl = f.flashlights;
    log::Line("game: found the table of flashlights (+%s, %u slots of %u bytes, direction +%s, state +%s), the player's in slot %u, its "
              "copy in a frame's parameters (+%s) and the job that gathers a frame's lights from it (+%s)",
              found::Hex(fl.table).c_str(), fl.count, fl.slotBytes, found::Hex(fl.direction).c_str(), found::Hex(fl.flags).c_str(), fl.playerSlot,
              found::Hex(fl.frameCopy).c_str(), found::Hex(fl.collector).c_str());
    const found::Found::Joints& j = f.joints;
    log::Line("game: found an object's joints: its animation data (+%s, field +%s), a joint's index (+%s) and its locator (+%s, the "
              "animation data's joint cache at +%s)",
              found::Hex(j.animOf).c_str(), found::Hex(j.anim).c_str(), found::Hex(j.indexOf).c_str(), found::Hex(j.locatorOf).c_str(),
              found::Hex(j.cache).c_str());
    log::Line("game: found the move controller's facing step (+%s)", found::Hex(f.moveFacing).c_str());
    if (const auto& a = f.lookAt.glance)
        log::Line("game: found the look-at controller (+%s, request +%s) and its idle glance's ask: priority %u, chain %u, rate %g, mode %u",
                  found::Hex(f.lookAt.controller).c_str(), found::Hex(f.lookAt.request).c_str(), a->priority, a->chain, a->rate,
                  static_cast<unsigned>(a->mode));
    if (const auto& d = fl.drawn)
        log::Line("game: the collector draws a flashlight while its state byte masked with 0x%X reads %u", static_cast<unsigned>(d->mask),
                  static_cast<unsigned>(d->value));
    else
        log::Line("game: the collector's drawn test was not found, so the log does not say when the player's flashlight is drawn: %s",
                  fl.drawnMissing.c_str());
    return f;
}

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    const auto off = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    if (p.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns collision off");
    feature::On("crosshair");
    if (p.absent.count("head")) off("head", "");
    else if (!f.lookAt.glance) feature::Off("head", ("the idle glance's ask was not found: " + f.lookAt.glanceMissing).c_str());
    else feature::On("head");
    if (p.absent.count("light-follow")) off("light-follow", "");
    else feature::On("light-follow");
    if (p.firstPerson) feature::On("first-person");
    else off("first-person", "the profile has no [first_person]");
    feature::On("ads");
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
    defaults.cutscenesOff =
        "the Naughty Dog engine backend holds the pose while the camera on top of the player's camera stack is an animated one, "
        "which is how the game plays its cutscenes, and cannot tell a cutscene from the game's other animated cameras";
    defaults.firstPerson = gameProfile.firstPerson.has_value();
    if (gameProfile.firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(module, f, *g_trackers, config, gameProfile);
    ReportFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, true, gameProfile.firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::nd
