// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <exception>
#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "first_person.h"
#include "game.h"
#include "head_hide.h"
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::ctg {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

void LogFeatures(const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::On("gates");
    feature::Off("ads", "not built: where the game keeps its aim state has not been found, so aim modes do nothing");
    if (!p.reticle) feature::Off("crosshair", "the profile has no [reticle]");
    if (!p.firstPerson) feature::Off("first-person", "the profile has no [first_person]");
    else if (fp::Installed()) feature::On("first-person");
    feature::Off("head", "not built: the character's head does not turn with the player's");
    feature::Off("lean-collision", "not built: no world trace of the game's is used, so a lean can go through walls");
    feature::Off("light-follow", "not built: no light the character carries has been looked for");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    game::Init(base);
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), base);
    const found::Found f = found::Discover(image);
    log::Line("game: found the rl_camera copy +0x%X (sync +0x%X, camera block +0x%X) and the pause, photo mode and cinematic state "
              "(+0x%X, +0x%X, +0x%X) in %llu ms",
              f.camera.copy, f.camera.sync, f.camera.block, f.gates.paused, f.gates.photo, f.gates.cinematic, GetTickCount64() - started);
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.firstPerson = gameProfile.firstPerson.has_value();
    if (gameProfile.firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    // The cinematic hold (held.h) is the one CutsceneTracking lifts.
    defaults.cutscenes = true;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    if (gameProfile.firstPerson) {
        // First person is the profile's addition: when the game's code does not read as expected it stays off and
        // says why, and the head pose still runs.
        try {
            const found::Player player = found::DiscoverPlayer(image);
            log::Line("game: found the local player's entry +0x%X (record +0x%X) and the bone's world position +0x%X, asked for 'head' at +0x%X",
                      player.player, player.record, player.bone, player.headName);
            std::optional<found::Strafe> strafe;
            try {
                strafe = found::DiscoverStrafe(image);
                log::Line("game: found update_weapon_ready +0x%X and the avatar lookup +0x%X", strafe->weaponReady, strafe->avatarOf);
            } catch (const std::exception& e) {
                log::Line("first person: the game's strafe was not found, so the character turns to where it moves: %s", e.what());
            }
            fp::Install(player, strafe, f, *gameProfile.firstPerson);
            try {
                const found::MultiMesh m = found::DiscoverMultiMesh(image);
                head_hide::Install(m);
                log::Line("game: found the multi-mesh submit +0x%X (view mask [[+0x%X] + 0x%X][+0x%X], the camera's bits at renderer [[+0x%X] + 0x%X] "
                          "+0x%X and +0x%X, position +0x%X, meshes +0x%X, mesh data +0x%X), to hide the head pieces while the view is at the eye",
                          m.submit, m.maskOwner, m.maskArray, m.maskIndex, m.scene, m.renderer, m.mainBit, m.secondBit, m.position, m.lods, m.meshData);
            } catch (const std::exception& e) {
                log::Line("first person: the head pieces stay in view, the game's mesh submit does not read as the backend expects: %s", e.what());
            }
        } catch (const std::exception& e) {
            log::Line("first person: off: %s", e.what());
            feature::Off("first-person", std::string("the player's head bone or the game's strafe could not be put to use: ") + e.what());
        }
    }
    if (gameProfile.reticle) uht::hold::Require("crosshair");
    view::Install(*g_trackers, config, gameProfile, f);
    if (gameProfile.reticle) {
        try {
            const found::Reticle r = found::DiscoverReticle(image, f.camera);
            log::Line("game: found the crosshair's offset +0x%X, placed by +0x%X from the game state's frame +0x%X (screen +0x%X x +0x%X, canvas %gx%g)",
                      r.send, r.compute, r.frame, r.screenWidth, r.screenHeight, r.canvasWidth, r.canvasHeight);
            view::InstallReticle(r, *gameProfile.reticle);
            uht::hold::Installed("crosshair");
        } catch (const std::exception& e) {
            uht::hold::Missing("crosshair", std::string("the game's offset for its crosshair could not be put to use: ") + e.what());
        }
    }
    LogFeatures(gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false, fp::Installed() ? std::function<void()>(&fp::Toggle) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::ctg
