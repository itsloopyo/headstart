// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hotkeys.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "cameraunlock/input/hotkey_poller.h"
#include "cameraunlock/input/hotkey_poller_swap.h"
#include "cameraunlock/input/key_binding_registration.h"
#include "cameraunlock/input/key_bindings.h"
#ifndef _WIN32
#include "cameraunlock/os/win32.h"
#endif

namespace uht::hotkeys {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::TrackingMode;
using cameraunlock::input::KeyBinding;

// Never freed, so no static destructor joins the polling thread at exit.
cameraunlock::input::HotkeyPollerSwap& g_swap = *new cameraunlock::input::HotkeyPollerSwap();
view::Trackers* g_trackers = nullptr;
// What Register was given, for the poller an edit to a key builds.
bool g_aiming = false;
std::function<void()> g_firstPerson;
// The key lists the poller polling now was built from.
Config g_keys;

std::vector<KeyBinding> Bindings(const char* key, const std::string& list) {
    const cameraunlock::input::KeyBindingsParseResult parsed = cameraunlock::input::ParseKeyBindings(list);
    if (!parsed.ok()) throw std::logic_error(std::string(key) + "='" + list + "': " + parsed.error);
    return parsed.bindings;
}

// A poller with `config`'s key lists on it, not yet started.
std::unique_ptr<cameraunlock::input::HotkeyPoller> Build(const Config& config) {
    auto poller = std::make_unique<cameraunlock::input::HotkeyPoller>();
    cameraunlock::input::RegisterKeyBindings(*poller, Bindings("ToggleKey", config.toggle_key_name), g_swap.Gated([] {
        if (view::StoppedForAntiCheat()) {
            log::Line("hotkey: tracking stays off, since anti-cheat was found running");
            return;
        }
        const bool enabled = !view::TrackingEnabled();
        view::SetTrackingEnabled(enabled);
        log::Line("hotkey: tracking %s", enabled ? "on" : "off");
    }));
    cameraunlock::input::RegisterKeyBindings(
        *poller, Bindings("CycleTrackingModeKey", config.cycle_tracking_mode_key_name), g_swap.Gated([] {
            const TrackingMode mode = g_trackers->CycleMode();
            log::Line("hotkey: tracking mode %s", mode == TrackingMode::RotationOnly   ? "rotation only"
                                                  : mode == TrackingMode::PositionOnly ? "position only"
                                                                                       : "rotation and position");
            config::SaveTrackingMode(mode);
        }));
    cameraunlock::input::RegisterKeyBindings(*poller, Bindings("YawModeKey", config.yaw_mode_key_name), g_swap.Gated([] {
        if (view::WorldSpaceYawPinned()) {
            log::Line("hotkey: yaw mode stays %s, which this game's profile pins", view::WorldSpaceYaw() ? "world" : "local");
            return;
        }
        const bool world = !view::WorldSpaceYaw();
        view::SetWorldSpaceYaw(world);
        log::Line("hotkey: yaw mode %s", world ? "world" : "local");
        config::SaveWorldSpaceYaw(world);
    }));
    if (g_aiming)
        cameraunlock::input::RegisterKeyBindings(*poller, Bindings("TrueFreeLookKey", config.true_free_look_key_name), g_swap.Gated([] {
            const cameraunlock::ads::AimMode mode = cameraunlock::ads::NextAimMode(view::AimMode());
            view::SetAimMode(mode);
            log::Line("hotkey: %s", cameraunlock::ads::AimModeLabel(mode));
            config::SaveAimMode(mode);
        }));
    if (g_firstPerson) {
        log::Line("hotkeys: first person is %s", config.first_person_key_name.empty() ? "unbound" : config.first_person_key_name.c_str());
        cameraunlock::input::RegisterKeyBindings(*poller, Bindings("FirstPersonKey", config.first_person_key_name), g_swap.Gated(g_firstPerson));
    }
    return poller;
}

}  // namespace

bool KeysDiffer(const Config& a, const Config& b, bool aiming, bool firstPerson) {
    return a.toggle_key_name != b.toggle_key_name || a.cycle_tracking_mode_key_name != b.cycle_tracking_mode_key_name ||
           a.yaw_mode_key_name != b.yaw_mode_key_name || (aiming && a.true_free_look_key_name != b.true_free_look_key_name) ||
           (firstPerson && a.first_person_key_name != b.first_person_key_name);
}

void Register(const Config& config, view::Trackers& trackers, bool aiming, std::function<void()> firstPerson) {
    g_trackers = &trackers;
    g_aiming = aiming;
    g_firstPerson = std::move(firstPerson);
    g_keys = config;
#ifndef _WIN32
    if (const std::string why = cameraunlock::os::KeyboardProblem(); !why.empty())
        log::Line("hotkeys: no key works in this game: %s", why.c_str());
#endif
    g_swap.Start(Build(config));
    config::Watch([](const Config& c) {
        g_trackers->Apply(c);
        Rebind(c);
    });
}

void Rebind(const Config& config) {
    if (!KeysDiffer(config, g_keys, g_aiming, static_cast<bool>(g_firstPerson))) return;
    try {
        g_swap.Swap(Build(config));
    } catch (const std::runtime_error& e) {
        log::Line("hotkeys: %s", e.what());
        // The old poller did not start again either, so no key works: the edit throws, and the
        // watcher stops and says why.
        if (!g_swap.Current()->IsRunning()) throw;
        return;
    }
    g_keys = config;
    log::Line("hotkeys: now ToggleKey=%s CycleTrackingModeKey=%s YawModeKey=%s%s%s%s%s, from the edit", config.toggle_key_name.c_str(),
              config.cycle_tracking_mode_key_name.c_str(), config.yaw_mode_key_name.c_str(), g_aiming ? " TrueFreeLookKey=" : "",
              g_aiming ? config.true_free_look_key_name.c_str() : "", g_firstPerson ? " FirstPersonKey=" : "",
              g_firstPerson ? config.first_person_key_name.c_str() : "");
}

}  // namespace uht::hotkeys
