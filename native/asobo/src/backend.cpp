// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::asobo {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;
std::unique_ptr<cameraunlock::memory::pe::Image> g_image;
std::unique_ptr<cameraunlock::memory::pe::Rtti> g_rtti;

void LogFeatures(const profile::Profile& p, const found::Found& f) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::On("gates");
    if (f.gui) feature::On("crosshair");
    feature::On("ads");
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (!f.skeleton) feature::Off("first-person", "the characters' bones are not read: " + f.skeletonMissing);
    else feature::On("first-person");
    feature::Off("head", "not built: nothing turns Amicia's head bone with the player's head");
    feature::Off("lean-collision", "not built: no world trace of the game's is found, so a lean can go through walls");
    feature::Off("light-follow", "not built: the torch Amicia carries in later chapters is not found");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    game::Init(base);
    g_image = std::make_unique<cameraunlock::memory::pe::Image>(reinterpret_cast<const std::uint8_t*>(base), base);
    g_rtti = std::make_unique<cameraunlock::memory::pe::Rtti>(*g_image);
    const cameraunlock::memory::pe::Rtti& rtti = *g_rtti;
    const found::Found f = found::Discover(*g_image, rtti);
    const found::View& v = f.view;
    log::Line("game: %zu classes with RTTI; found the viewport's draw setup (+0x%X) and the camera (world +0x%X, view +0x%X, fov +0x%X) in %llu ms",
              rtti.Count(), v.setup, v.camera.world, v.camera.view, v.camera.fov, GetTickCount64() - started);
    if (f.gui)
        log::Line("game: found the GUI's window position (x +0x%X, y +0x%X) and its setters (+0x%X, +0x%X), children +0x%X, next sibling +0x%X",
                  f.gui->posX, f.gui->posY, f.gui->setPosX, f.gui->setPosY, f.gui->firstChild, f.gui->nextSibling);
    else
        log::Line("game: the GUI is not read: %s", f.guiMissing.c_str());
    if (f.skeleton)
        log::Line("game: found the bones (skeleton slots +0x%X, count +0x%X; a bone's name key +0x%X, model matrix +0x%X, parent +0x%X; the node's world matrix +0x%X)",
                  f.skeleton->bones, f.skeleton->boneCount, f.skeleton->boneKey, f.skeleton->boneModel, f.skeleton->boneParent, f.skeleton->nodeWorld);
    else
        log::Line("game: the bones are not read, so there is no first person: %s", f.skeletonMissing.c_str());
    if (f.palette)
        log::Line("game: found the skin matrices (frame buffers +0x%X, %u bytes apart; lists +0x%X; %u-byte elements, the current matrix +0x%X and the previous +0x%X; a buffer's CPU copy +0x%X, GPU buffer +0x%X)",
                  f.palette->buffers, f.palette->bufferStride, f.palette->lists, f.palette->elementSize, f.palette->current, f.palette->previous,
                  f.palette->cpu, f.palette->gpu);
    else
        log::Line("game: the skin matrices are not read, so first person shows the head at the eye: %s", f.paletteMissing.c_str());

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    const bool firstPerson = gameProfile.firstPerson && f.skeleton;
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    defaults.cutscenesOff = "the Asobo backend holds the pose in CS_Class_WAITRTC, read as the player's character waiting on a cutscene, along with its other gates";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    setup.image = g_image.get();
    setup.rtti = g_rtti.get();
    if (!f.gui) uht::hold::Missing("crosshair", "the GUI the HUD's reticle is moved through is not read: " + f.guiMissing);
    view::Install(*g_trackers, config, gameProfile, setup);
    LogFeatures(gameProfile, f);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, true, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::asobo
