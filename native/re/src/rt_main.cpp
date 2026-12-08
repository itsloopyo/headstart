// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>
#include <cameraunlock/re_engine/app_entries.h>
#include <cameraunlock/re_engine/exe.h>
#include <cameraunlock/re_engine/tdb.h>

#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#include "dev_console.h"
#endif

#include "camera.h"
#include "config.h"
#include "hotkeys.h"
#include "profile.h"
#include "rt/rt.h"
#include "trackers.h"

namespace {

namespace log = cameraunlock::logging;
namespace rt = uht::re::rt;

std::unique_ptr<uht::view::Trackers> g_trackers;

// How long a game still starting up is waited for before discovery gives up.
constexpr auto kStartupWait = std::chrono::minutes(10);
constexpr DWORD kRetryMs = 1000;

// via.Application's instance is found from its methods' code, so the code
// decoder is found before the stage list.
void DiscoverOnce() {
    if (!rt::Tdb::Discovered()) {
        rt::Tdb::Discover(rt::LayoutFor);
        rt::Tdb::ResolveMethodCode();
    }
    rt::AppEntries::Discover();
}

// Injected while the game is still starting, the engine may not have built
// what discovery reads; it is looked for again until it has.
void Discover() {
    const auto t0 = std::chrono::steady_clock::now();
    std::string waitingFor;
    for (;;) {
        try {
            DiscoverOnce();
            break;
        } catch (const rt::NotReady& e) {
            if (std::chrono::steady_clock::now() - t0 > kStartupWait)
                throw std::runtime_error(std::string("the engine was still not ready after 10 minutes: ") + e.what());
            if (waitingFor != e.what()) {
                waitingFor = e.what();
                log::Line("discovery: waiting for the engine, %s", e.what());
            }
            Sleep(kRetryMs);
        }
    }
    const rt::Tdb& tdb = rt::Tdb::Get();
    log::Line("tdb: version %u, %u types", tdb.Version(), tdb.NumTypes());
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    log::Line("discovery: complete in %lld ms", static_cast<long long>(ms));
}

}  // namespace

namespace uht::re {

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    Discover();
    const uht::re::profile::Profile game = uht::re::profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("game: profile %s%s%s", game.source.c_str(), game.name.empty() ? "" : ", ", game.name.c_str());
    uht::GameDefaults defaults;
    if (game.light) defaults.lightMultiplier = game.light->multiplier;
    defaults.firstPerson = game.firstPerson.has_value();
    for (const uht::re::profile::GateCheck& g : game.gate) defaults.cutscenes = defaults.cutscenes || g.cutscene;
    if (!defaults.cutscenes) defaults.cutscenesOff = uht::profile::NoCutsceneGate(game.gate);
    const uht::Config config = uht::config::Load(dir, defaults);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    // The free look marker's Present hook is made with MinHook, before the
    // first frame can ask for it.
    cameraunlock::hooks::InitializeHooksOrThrow();
#ifdef UHT_DEV_INPUT
    // Before the frame hooks go in: the console's folder is read on the game thread.
    uht::re::dev::Start(dir);
#endif
    uht::re::camera::Install(*g_trackers, config, game);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    uht::hotkeys::Register(config, *g_trackers, game.ads.has_value(), uht::re::camera::HasFirstPerson() ? std::function<void()>(&uht::re::camera::ToggleFirstPerson)
                                                             : std::function<void()>{});
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::re
