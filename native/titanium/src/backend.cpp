// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "chase.h"
#include "headhide.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include "hud.h"
#include <cameraunlock/memory/pe_image.h>
#include "profile.h"
#include "strafe.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::titanium {
namespace {

namespace hooks = cameraunlock::hooks;
namespace log = cameraunlock::logging;

// The engine is a module of its own beside the exe, which the exe loads before
// it makes its window.
constexpr wchar_t kEngineModule[] = L"prototype2engine.dll";

std::unique_ptr<uht::view::Trackers> g_trackers;

// What keeps first person from running as a modern shooter's would, empty when
// nothing does: without the strafe the body turns under the view, without the
// chase camera's hold the view swings round by itself, and without the pose
// the profile's hidden head stays at the eyes.
std::string FirstPersonMissing(const found::Found& f, const profile::Profile& p) {
    if (!p.firstPerson) return "the profile has no [first_person]";
    if (!f.player.value) return "the game's player functions were not found: " + f.player.why;
    if (!f.strafe.value) return "the firearm strafe's heading step was not found, so the body would turn under the view: " + f.strafe.why;
    if (!f.chase.value) return "the chase camera's update was not found, so the view would turn by itself: " + f.chase.why;
    if (!p.firstPerson->hide.empty() && !f.headHide.value)
        return "the player's pose was not found, so the head the profile hides would stay at the eyes: " + f.headHide.why;
    return {};
}

void LogFeatures(const found::Found& f, const profile::Profile& p) {
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::On("ads");
    feature::Off("lean-collision", "not built: no world trace of the engine's is found, so a lean can take the camera into a wall");
    if (f.hud.value) feature::On("crosshair");
    feature::Off("head", "not built: the player's head joint is not turned, so Heller's head stays as the animation leaves it");
    // The engine's only headlights are vehicles' (rm_EnableVehicleHeadlights,
    // SetVehicleHeadlight); it names no flashlight or torch.
    feature::Off("light-follow", "the player carries no light");
    if (const std::string missing = FirstPersonMissing(f, p); !missing.empty()) feature::Off("first-person", missing);
    else if (!f.states.value || !f.cameras.value)
        feature::Off("first-person", "the game's states or its camera manager were not found, so play cannot be told from a menu or a cutscene and first "
                                     "person is held throughout");
    else feature::On("first-person");
    if (!f.states.value)
        feature::Off("gates", "the game's states were not found, so a menu cannot be told from play and the view is held clean throughout: " + f.states.why);
    else if (!f.player.value)
        feature::Off("gates", "the player's script functions were not found, so death cannot be told from play and the view is held clean throughout: " +
                                  f.player.why);
    else if (!f.cameras.value)
        feature::Off("gates", "the camera manager was not found, so the view is held clean throughout unless CutsceneTracking is on: " + f.cameras.why);
    else feature::On("gates");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const HMODULE engine = GetModuleHandleW(kEngineModule);
    if (!engine) throw std::runtime_error("prototype2engine.dll is not loaded in this process");
    const auto base = reinterpret_cast<std::uintptr_t>(engine);
    const cameraunlock::memory::pe::Image image(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::uint32_t>(base));
    game::Init(base);
    const found::Found f = found::Discover(image);
    const found::Camera& c = f.camera;
    log::Line("game: found pure3d::Camera (vtable RVA 0x%X, view +0x%X, world +0x%X, hfov +0x%X, near +0x%X, SetFOV RVA 0x%X) and the viewport's hand-over (RVA 0x%X) in %llu ms",
              c.vtable, c.view, c.world, c.hfov, c.nearPlane, c.setFov, f.handover.function, GetTickCount64() - started);
    if (f.cameras.value)
        log::Line("game: found the camera manager (global RVA 0x%X, flags +0x%X: game bit %d, dramatic %d, scripted %d, framer %d)",
                  f.cameras.value->global, f.cameras.value->flags, f.cameras.value->game, f.cameras.value->dramatic, f.cameras.value->scripted,
                  f.cameras.value->framer);
    else
        log::Line("game: the camera manager was not found: %s", f.cameras.why.c_str());
    if (f.states.value)
        log::Line("game: found the game states (table RVA 0x%X, %u bytes an entry, running RVA 0x%X, the NIS state %u, InGameState's vtable RVA 0x%X)",
                  f.states.value->table, f.states.value->stride, f.states.value->running, f.states.value->nis, f.states.value->inGame);
    else
        log::Line("game: the game states were not found: %s", f.states.why.c_str());
    if (f.hud.value)
        log::Line("game: found FEHudTargeting's update (RVA 0x%X) and the reticles %s and %s (elements +0x%X, +0x%X)", f.hud.value->update,
                  f.hud.value->weapon.path.c_str(), f.hud.value->vehicle.path.c_str(), f.hud.value->weapon.element, f.hud.value->vehicle.element);
    else
        log::Line("game: the HUD's reticles were not found: %s", f.hud.why.c_str());
    if (f.player.value)
        log::Line("game: found the player's script functions go_GetLocalPlayer (RVA 0x%X), go_GetJointPosition (RVA 0x%X), go_IsInVehicle (RVA 0x%X) and "
                  "go_IsDead (RVA 0x%X)",
                  f.player.value->local, f.player.value->joint, f.player.value->inVehicle, f.player.value->dead);
    else
        log::Line("game: the player's script functions were not found: %s", f.player.why.c_str());
    if (f.strafe.value)
        log::Line("game: found the firearm strafe's heading step (RVA 0x%X, object handle +0x%X)", f.strafe.value->step, f.strafe.value->handle);
    else
        log::Line("game: the firearm strafe's heading step was not found: %s", f.strafe.why.c_str());
    if (f.chase.value)
        log::Line("game: found the chase camera's update (RVA 0x%X, frame message 0x%X) and look-ahead (RVA 0x%X); look clock +0x%X, tunables +0x%X (wall speed +0x%X), "
                  "look-ahead yaw +0x%X pitch +0x%X",
                  f.chase.value->update, f.chase.value->frameMessage, f.chase.value->lookAhead, f.chase.value->sinceLook, f.chase.value->tunables, f.chase.value->wallSpeed,
                  f.chase.value->aheadYaw, f.chase.value->aheadPitch);
    else
        log::Line("game: the chase camera's update was not found: %s", f.chase.why.c_str());
    if (f.headHide.value)
        log::Line("game: found the player's pose (matrix build RVA 0x%X, joint index RVA 0x%X, scales +0x%X, rest scales +0x%X, parents +0x%X, ~Pose RVA 0x%X)",
                  f.headHide.value->rebuild, f.headHide.value->jointIndex, f.headHide.value->scales, f.headHide.value->restScales, f.headHide.value->parents,
                  f.headHide.value->destroy);
    else
        log::Line("game: the player's pose was not found, so first person cannot hide the head: %s", f.headHide.why.c_str());

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", gameProfile.name.c_str(), gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    // The backend holds the pose itself for an in-engine cinematic and a
    // camera the game runs in place of the player's (view.cpp HeldBy), and
    // CutsceneTracking lets those through.
    defaults.cutscenes = true;
    const bool firstPerson = FirstPersonMissing(f, gameProfile).empty();
    defaults.firstPerson = firstPerson;
    if (firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.found = f;
    // A part that cannot be installed leaves none of the others hooked: a posed
    // camera with no toggle key would be worse than the game's own.
    if (!f.hud.value) uht::hold::Missing("crosshair", "the HUD's reticles were not found: " + f.hud.why);
    try {
        if (firstPerson) strafe::Install(*f.strafe.value, *f.player.value);
        if (firstPerson) chase::Install(*f.chase.value);
        if (firstPerson && !gameProfile.firstPerson->hide.empty())
            headhide::Install(*f.headHide.value, *f.player.value, gameProfile.firstPerson->hide);
        view::Install(*g_trackers, config, gameProfile, setup);
        if (f.hud.value) hud::Install(*f.hud.value);
        hotkeys::Register(config, *g_trackers, true, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    } catch (...) {
        if (const auto s = hooks::HookManager::Instance().DisableAllHooks(); s != hooks::HookStatus::Ok)
            log::Line("backend: the hooks could not all be taken off: %s", hooks::HookStatusToString(s));
        throw;
    }
    LogFeatures(f, gameProfile);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::titanium
