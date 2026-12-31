// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "addresses.h"
#include "aim.h"
#include "aim_hold.h"
#include "config.h"
#include "crosshair.h"
#include "discover.h"
#include "eyes.h"
#include "feature_log.h"
#include "game.h"
#include "hotkeys.h"
#include "image.h"
#include "lean.h"
#include "profile.h"
#include "rtti.h"
#include "trackers.h"
#include "view.h"
#include "weapon.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::red {
namespace {

namespace log = cameraunlock::logging;

rtti::Engine g_engine;
// Set once a read of the game has failed: from then on the frame
// tick only computes the pose, so the stop's gate eases it out.
bool g_readsStopped = false;
bool g_crosshairOn = false;
// A crosshair call that threw leaves the crosshair to the game, which draws it at the centre
// while the head pose stays on, so it is tried again soon: after 1 s, and no more than 30 s.
uht::hold::Retry g_crosshairRetry("crosshair", 1000);
// The profile's [game] crosshair names the backend's, so a failure is tried again.
bool g_crosshairWanted = false;
bool g_weaponOn = true;
// The rounds are kept on the clean view. When they are not the gun is not either: it points
// along the drawn view, where they go.
std::atomic<bool> g_shotsOnAim{true};

using TickFn = std::uintptr_t (*)(void* self, void* app);
TickFn g_tick = nullptr;
std::uint64_t g_countsLoggedAt = 0;
constexpr std::uint64_t kCountsEveryMs = 60000;

std::unique_ptr<uht::view::Trackers> g_trackers;
std::unique_ptr<uht::view::PoseApplier> g_applier;

// The crosshair back to the game, every root it moved back at rest.
void CrosshairOff() {
    if (!g_crosshairOn) return;
    g_crosshairOn = false;
    try {
        crosshair::Off();
    } catch (const std::exception& e) {
        log::Line("crosshair: a root could not be put back at rest: %s", e.what());
    }
}

// The weapon view off for the rest of the run, the rig and the camera put back.
void WeaponOff() {
    if (!g_weaponOn) return;
    g_weaponOn = false;
    try {
        weapon::Off();
    } catch (const std::exception& e) {
        log::Line("weapon: the rig or the camera could not be put back: %s", e.what());
    }
}

// The reflection made ready, retried each tick until the engine has made it.
void MakeReflectionReady() {
    try {
        rtti::Init(g_engine);
    } catch (const std::exception& e) {
        static std::string last;
        if (last != e.what()) log::Line("rtti: not yet: %s", e.what());
        last = e.what();
    }
}

void Work() {
    if (!rtti::Ready()) MakeReflectionReady();
    if (!rtti::Ready()) {
        view::Tick();
        return;
    }
    try {
        game::Tick();
    } catch (const std::exception& e) {
        g_readsStopped = true;
        log::Line("game: a read failed, and the pose stays off for this run: %s", e.what());
        game::Stop(std::string("a read of the game failed: ") + e.what());
        CrosshairOff();
        WeaponOff();
        view::Tick();
        return;
    }
    // The pose after the read of the game (its FOV and gates) and before the
    // crosshair, which is placed for this pose.
    view::Tick();
    lean::Cast();
    try {
        eyes::Aim();
    } catch (const std::exception& e) {
        uht::hold::HoldBriefly("crosshair", std::string("the cast for the mark in the headset failed: ") + e.what());
    }
    if (g_weaponOn && g_shotsOnAim.load(std::memory_order_relaxed)) {
        try {
            weapon::Tick();
        } catch (const std::exception& e) {
            uht::hold::Missing("weapon-view", std::string("a call failed, and the weapon is not kept on the aim for this run: ") + e.what());
            WeaponOff();
        }
    }
    if (g_crosshairRetry.Held()) {
        g_crosshairRetry.Tick();
        if (!g_crosshairRetry.Held()) {
            crosshair::Resume();
            g_crosshairOn = true;
        }
    }
    if (g_crosshairOn) {
        try {
            crosshair::Tick();
            g_crosshairRetry.Worked();
        } catch (const std::exception& e) {
            if (g_crosshairWanted) {
                log::Line("crosshair: a call failed, and the crosshair is left to the game: %s", e.what());
                g_crosshairRetry.Failed(std::string("a call that places the crosshair failed: ") + e.what());
            } else {
                log::Line("crosshair: a call failed, and the crosshair is left to the game for this run: %s", e.what());
            }
            CrosshairOff();
        }
    }
}

void LogCounts() {
    const std::uint64_t now = GetTickCount64();
    if (now - g_countsLoggedAt <= kCountsEveryMs) return;
    g_countsLoggedAt = now;
    const aim::Counts c = aim::Take();
    if (c.checked) log::Line("aim: %u rounds checked, %u turned back onto the clean view, %u already on it", c.checked, c.turned, c.clean);
    if (g_crosshairOn) {
        const crosshair::Counts x = crosshair::Take();
        log::Line("crosshair: %u controllers, %u frames moved, %u controller calls seen (%u off the tick's thread) of %u script calls",
                  x.controllers, x.moved, x.seen, x.offThread, x.calls);
    }
}

std::uintptr_t Tick(void* self, void* app) {
    eyes::Tick();
    if (g_readsStopped) {
        view::Tick();
    } else {
        Work();
    }
    eyes::Settle();
    LogCounts();
    return g_tick(self, app);
}

rtti::Engine EngineAt(std::uintptr_t base, const discover::Found& found) {
    rtti::Engine e;
    e.getRtti = reinterpret_cast<void* (*)()>(base + found.getRtti);
    e.stackVtbl = reinterpret_cast<void*>(base + found.stackVtbl);
    e.executeScripted = reinterpret_cast<bool (*)(void*, void*, void*)>(base + found.executeScripted);
    e.executeNative = reinterpret_cast<bool (*)(void*, void*)>(base + found.executeNative);
    e.gameEngine = reinterpret_cast<void**>(base + found.gameEngine);
    e.findProperty = reinterpret_cast<void* (*)(void*, std::uint64_t)>(base + found.findProperty);
    e.valuePtr = reinterpret_cast<void* (*)(void*, void*)>(base + found.valuePtr);
    e.freeRefCount = reinterpret_cast<void (*)(void*)>(base + found.freeRefCount);
    e.kinds = found.kinds;
    return e;
}

void HookTick(std::uintptr_t base, const discover::Found& found) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* tick = reinterpret_cast<void*>(base + found.tick);
    cameraunlock::hooks::CreateHookOrThrow(tick, &Tick, &g_tick, "the frame tick");
    cameraunlock::hooks::EnableHookOrThrow(tick, "the frame tick");
}

void LogProfileFeatures(const profile::Profile& p) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else feature::On("lean-collision");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (p.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "the profile names no aiming state"));
}

// The crosshair's detour, which the frame tick already running may use the
// moment it is on.
void InstallCrosshair(std::uintptr_t base, const discover::Found& found, bool wanted) {
    const std::string off = crosshair::Install(base, found);
    g_crosshairOn = off.empty();
    if (g_crosshairOn) uht::hold::Installed("crosshair");
    else if (wanted) uht::hold::Missing("crosshair", off);
    else feature::Off("crosshair", off);
}

void LogFeaturesNotBuilt() {
    feature::Off("head", "the REDengine backend does not turn V's head yet");
    feature::Off("light-follow", "V carries no light: the game has no torch or headlamp");
    feature::Off("first-person", "the game is first person; the vehicle chase camera is tracked as it is");
}

}  // namespace

void RunBackend(HMODULE self) {
    // The fleet mod moves the same camera from its own RED4ext plugin; two
    // head poses on one camera fight.
    if (GetModuleHandleW(L"HeadTrackingAim.dll"))
        throw std::runtime_error(
            "the cyberpunk-2077-headtracking mod (red4ext\\plugins\\HeadTrackingAim.dll) is running in this game; "
            "HeadStart stands aside while it does");

    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const image::Image image(reinterpret_cast<const std::uint8_t*>(base));
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exeDir = exe.substr(0, exe.find_last_of(L"\\/"));
    const std::uint64_t started = GetTickCount64();
    const addresses::File file = addresses::Load(exeDir + L"\\cyberpunk2077_addresses.json", image);
    const discover::Found found = discover::Discover(image, file);
    rtti::CheckStackContext(found.stackContext);
    log::Line("game: read %zu entries of the game's address file and found the reflection (a call's object at stack +0x%X, "
              "type kind at vtable +0x%X: fundamental %u, class %u, enum %u, handle %u, weak handle %u), the frame tick and the "
              "camera's params builder (its pose at +0x%X, quaternion +0x%X) in %llu ms",
              file.Count(), found.stackContext, found.kinds.slot, found.kinds.fundamental, found.kinds.cls, found.kinds.enm,
              found.kinds.handle, found.kinds.weakHandle, found.poseOffset, found.poseQuat, GetTickCount64() - started);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    static const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (gameProfile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*gameProfile.worldSpaceYaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    g_applier = std::make_unique<uht::view::PoseApplier>(g_trackers->Of(0));

    g_engine = EngineAt(base, found);
    game::Init(gameProfile);
    HookTick(base, found);

    // Before the view's hook, so no frame is posed with a round free to follow the drawn view.
    const std::string aimOff = aim::Install(base, found);
    if (aimOff.empty()) uht::hold::Installed("aim");
    else {
        g_shotsOnAim.store(false, std::memory_order_relaxed);
        uht::hold::Missing("aim", aimOff);
    }
    g_crosshairWanted = gameProfile.crosshair.rfind("backend:", 0) == 0;
    if (aimOff.empty() && g_crosshairWanted) uht::hold::Require("crosshair");
    view::Install(base, found, *g_applier, gameProfile, lean::Query(gameProfile));
    try {
        view::InstallFoliage(base, stereo_sites::FindFoliage(image));
    } catch (const std::exception& e) {
        log::Line("view: the game chooses the plants in view from where the aim faces, so some are missing to the side the head turns to: %s", e.what());
    }

#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value());

    eyes::Install(base, image, self, lean::RestQuery(gameProfile), 100 * gameProfile.eyeRaiseM);

    LogProfileFeatures(gameProfile);
    if (aimOff.empty()) InstallCrosshair(base, found, g_crosshairWanted);
    else feature::Off("crosshair", "the shots go to the middle of the screen, where the game draws it: " + aimOff);
    LogFeaturesNotBuilt();
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::red
