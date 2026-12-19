// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "backend_setup.h"
#include "camera_setter.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "feature_log.h"
#include "head_look.h"
#include "head_turn.h"
#include "hotkeys.h"
#include "lean.h"
#include "native_gates.h"
#include "natives.h"
#include "online_guard.h"
#include "rage_profile.h"
#include "reticle.h"
#include "script_tick.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::rage {
namespace {

namespace log = cameraunlock::logging;

// Injected early, the game may not have loaded its registration code yet.
constexpr auto kRetryEvery = std::chrono::seconds(2);
// RDR2 registers 7127 natives through one function; far fewer is not the table.
constexpr std::size_t kMinNatives = 1000;

long long MsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

NativeTable FindTable(const setup::Image& image) {
    std::string why, lastWhy;
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        if (auto table = FindNatives(image.base, image.size, kMinNatives, why)) {
            log::Line("natives: %zu registered through RVA 0x%llx, found in %lld ms (attempt %d)", table->handlers.size(),
                      static_cast<unsigned long long>(table->registrar - image.base), MsSince(t0), attempt);
            return std::move(*table);
        }
        if (why != lastWhy) log::Line("natives: %s; asking again", (lastWhy = why).c_str());
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// A native's handler by the name the profile gives it, logged.
using Handler = std::function<std::uintptr_t(const std::string&)>;

// What the hooks and the script tick read for the game's life.
struct Running {
    std::optional<NativeGates> gates;
    std::vector<std::uintptr_t> aiming;
    std::uintptr_t forceFirstPerson = 0;
    std::atomic<bool> firstPersonOn{false};
    head::Natives headLook;
    online::Guard guard;
};
Running g_run;
std::unique_ptr<uht::view::Trackers> g_trackers;

// Trips the online guard. Disabled, not removed: a render thread may still be
// inside a detour or its trampoline, so both stay mapped and the backend
// stays loaded.
void DisableHooks(const std::string& why) {
    log::Line("online: %s reads true; taking every hook out", why.c_str());
    if (const auto s = cameraunlock::hooks::HookManager::Instance().DisableAllHooks(); s != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("online: the hooks could not be taken out (%s); ending the game rather than run online",
                  cameraunlock::hooks::HookStatusToString(s));
        TerminateProcess(GetCurrentProcess(), 0xDEAD);
    }
    log::Line("online: hooks taken out, the game's code is as it shipped; the backend does nothing more");
}

// Why the pose is kept off a frame: the game is in an online session, or
// empty. The guard's own watch runs four times a second; the pose is never
// put on a frame drawn in a session it has not seen yet.
std::string InSession() {
    if (online::Tripped()) return "an online session";
    if (const std::string why = g_run.guard.Online(); !why.empty()) return "an online session (" + why + " reads true)";
    return {};
}

// The guard, once the game is seen in single player; unloads the backend when
// it starts in an online session.
void GuardOnline(HMODULE self, const profile::Profile& p, const Handler& handler) {
    g_run.guard.read = &ReadNativeLow;
    for (const std::string& name : p.online) g_run.guard.natives.emplace_back(name, handler(name));
    if (const std::string why = g_run.guard.Online(); !why.empty()) {
        log::Line("online: %s reads true at startup; the backend does not run in an online session and unloads", why.c_str());
        FreeLibraryAndExitThread(self, 0);
    }
}

// `t0` is when the search began, reading the image's functions included.
CameraSetter FindSetter(const setup::Image& image, const std::vector<FunctionRange>& functions,
                        std::chrono::steady_clock::time_point t0) {
    std::string why;
    const auto setter = FindCameraSetter(image.base, image.size, functions, why);
    const long long ms = MsSince(t0);
    if (!setter) throw std::runtime_error("camera setter: " + why);
    log::Line("view: camera setter at RVA 0x%llx (with the previous camera, its rows at +0x%x) and 0x%llx (the camera's "
              "rows at +0x%x), found in %lld ms",
              static_cast<unsigned long long>(setter->withPrevious - image.base), setter->previousCamera,
              static_cast<unsigned long long>(setter->current - image.base), setter->camera, ms);
    return *setter;
}

std::uint32_t FindViewProjection(const setup::Image& image, const std::vector<FunctionRange>& functions,
                                 const CameraSetter& setter) {
    const auto t0 = std::chrono::steady_clock::now();
    std::string why;
    const auto projection = FindProjection(image.base, image.size, functions, setter, why);
    if (!projection) throw std::runtime_error("projection: " + why);
    log::Line("view: projection at +0x%x, found in %lld ms", *projection, MsSince(t0));
    return *projection;
}

// Whether the sights are up, or empty for a profile that names no native for it.
std::function<bool()> Aiming(const profile::Profile& p, const Handler& handler) {
    if (p.ads)
        for (const std::string& name : p.ads->aiming) g_run.aiming.push_back(handler(name));
    if (g_run.aiming.empty()) return {};
    return [] {
        for (std::uintptr_t h : g_run.aiming)
            if (ReadNativeLow(h) != 0) return true;
        return false;
    };
}

uht::view::LeanQuery LeanCollision(const profile::Profile& p, const Handler& handler) {
    if (!p.collision.enabled) {
        feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
        return {};
    }
    const profile::LineProbe& lp = *p.lineProbe;
    const uht::view::LeanQuery query =
        lean::Query({handler(lp.player), handler(lp.start), handler(lp.result), lp.flags, lp.options, p.collision.radiusCm});
    log::Line("lean: kept %.0f cm off what the line probe meets (flags %lld, options %lld)", p.collision.radiusCm,
              static_cast<long long>(lp.flags), static_cast<long long>(lp.options));
    feature::On("lean-collision");
    return query;
}

// The first-person key's action, or empty for a profile with no [first_person].
std::function<void()> FirstPerson(const profile::Profile& p, const Handler& handler) {
    if (!p.firstPerson) {
        feature::Off("first-person", "no profile names a native that holds the game's first-person camera");
        return {};
    }
    const profile::FirstPerson& fp = *p.firstPerson;
    g_run.forceFirstPerson = handler(fp.force);
    g_run.firstPersonOn = fp.startOn;
    log::Line("first person: %s at start, held by %s from the script tick", fp.startOn ? "on" : "off", fp.force.c_str());
    feature::On("first-person");
    return [] {
        g_run.firstPersonOn = !g_run.firstPersonOn;
        log::Line("first person: %s (the toggle key)", g_run.firstPersonOn ? "held on" : "back to the game's choice");
    };
}

// Whether the game draws its first-person camera, or empty for a profile that leaves the eye where it is.
std::function<bool()> FirstPersonDrawn(const profile::Profile& p, const Handler& handler) {
    if (!p.firstPerson || p.firstPerson->active.empty()) return {};
    std::vector<std::uintptr_t> active;
    for (const std::string& name : p.firstPerson->active) active.push_back(handler(name));
    log::Line("first person: drawn from %.0f cm behind the game's eye", p.firstPerson->backCm);
    return [active] {
        return !uht::view::StoppedForAntiCheat() &&
               std::all_of(active.begin(), active.end(), [](std::uintptr_t h) { return ReadNativeLow(h) != 0; });
    };
}

void HeadLook(const profile::Profile& p, const Handler& handler) {
    if (!p.headLook) {
        feature::Off("head", "no profile names a native that turns the player's head, so the head moves as the game animates it");
        return;
    }
    const profile::HeadLook& h = *p.headLook;
    g_run.headLook = {handler(h.player), handler(h.look), handler(h.clear), h.flags, h.priority, g_run.guard};
    log::Line("head: %s turns the player's head along the drawn view once it is %.0f deg off the game's camera",
              h.look.c_str(), kHeadLookFromDeg);
    feature::On("head");
}

void Reticle(const profile::Profile& p, const setup::Image& image, const std::vector<FunctionRange>& functions) {
    if (!p.reticle) {
        feature::Off("crosshair", "the profile names no [reticle], so the game's reticle stays at the screen's centre");
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    std::string why;
    const auto place = reticle::Find(image.base, image.size, functions, why);
    if (!place) throw std::runtime_error("reticle: " + why);
    const double distanceM = p.reticle->distanceCm / 100.0;
    reticle::Install(*place, distanceM);
    log::Line("reticle: placed by RVA 0x%llx (its point at +0x%x, the UI's size through vtable +0x%x), found in %lld ms; "
              "the aim taken to land %.0f m out",
              static_cast<unsigned long long>(place->function - image.base), place->point, place->sizeSlot, MsSince(t0),
              distanceM);
    feature::On("crosshair");
}

void ScriptTick() {
    if (g_run.firstPersonOn) CallNoArgs(g_run.forceFirstPerson);
    if (g_run.headLook.look) head::Tick(g_run.headLook, g_run.firstPersonOn);
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    static const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", setup::ExeName());
    const profile::Profile& p = gameProfile;
    log::Line("profile: %s (%s)", p.name.c_str(), p.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(p);
    defaults.firstPerson = p.firstPerson.has_value();
    if (defaults.firstPerson) defaults.firstPersonKey = p.firstPerson->key;
    const Config config = config::Load(dir, defaults);

    const setup::Image image = setup::MainImage();
    const NativeTable table = FindTable(image);
    const Handler handler = [&](const std::string& name) {
        const auto it = table.handlers.find(p.natives.at(name));
        if (it == table.handlers.end()) throw std::runtime_error("native " + name + " is not registered in this build");
        log::Line("natives: %s at RVA 0x%llx", name.c_str(), static_cast<unsigned long long>(it->second - image.base));
        return it->second;
    };
    GuardOnline(self, p, handler);
    g_run.gates.emplace(p.gates, handler, &ReadNativeLow);

    // The registration code is loaded by now, and the camera code with it.
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<FunctionRange> functions = ImageFunctions(image.base);
    const CameraSetter setter = FindSetter(image, functions, t0);
    const std::uint32_t projection = FindViewProjection(image, functions, setter);

    setup::StartHooks();
    // On once every hook is in, so a reticle that is not found leaves the view clean rather than
    // posed with the reticle off the shot.
    uht::view::SetTrackingEnabled(false);
    setup::SetYaw(config.world_space_yaw, p.worldSpaceYaw);
    std::function<bool()> aiming = Aiming(p, handler);
    const uht::view::LeanQuery leanQuery = LeanCollision(p, handler);
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (aiming) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "no profile names a native that reads true while the sights are up"));
    feature::Off("light-follow", "the RAGE backend turns no carried light with the head");
    std::function<void()> toggleFirstPerson = FirstPerson(p, handler);
    HeadLook(p, handler);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(setter, {projection}, g_trackers->Of(0), [] { return g_run.gates->Held(); }, &InSession,
                  std::move(aiming), leanQuery, p.zoom.enabled, FirstPersonDrawn(p, handler),
                  p.firstPerson ? p.firstPerson->backCm : 0.0);
    Reticle(p, image, functions);
    if (!p.scriptTick.empty()) script::Install(handler(p.scriptTick), &ScriptTick);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    // After the last hook is in, so a trip finds every hook there to take out.
    online::Watch(g_run.guard, &DisableHooks);
    log::Line("online: single player; watching for an online session");
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    hotkeys::Register(config, *g_trackers, p.ads.has_value(), std::move(toggleFirstPerson));
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::rage
