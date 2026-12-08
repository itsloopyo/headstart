// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "id_discovery.h"
#include "id_profile.h"
#include "id_view_hook.h"
#include <cameraunlock/memory/process_memory.h>
#include "trackers.h"

namespace uht::idt {
namespace {

namespace log = ::cameraunlock::logging;

// The type tables and the renderer's strings are static data, there from the
// first instruction; a very early injection can look before the game's own
// loader has put the code in place; a retry waits for it.
constexpr auto kStartupWait = std::chrono::minutes(1);
constexpr auto kRetryEvery = std::chrono::seconds(2);

// The hook reads these for as long as the game runs.
std::unique_ptr<cameraunlock::memory::LoadedModule> g_module;
const cameraunlock::memory::ProcessMemory g_mem;
std::optional<Discovery> g_discovery;
std::unique_ptr<view::Trackers> g_trackers;

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s", gameProfile.source.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    const bool aiming = gameProfile.ads.has_value();

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    g_module = std::make_unique<cameraunlock::memory::LoadedModule>(base);
    const cameraunlock::memory::LoadedModule& module = *g_module;
    log::Line("module: base 0x%llx, size 0x%llx, %zu code and %zu writable sections", static_cast<unsigned long long>(base),
              static_cast<unsigned long long>(module.Map().end - base), module.Map().code.size(), module.Map().writable.size());

    const auto started = std::chrono::steady_clock::now();
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        DiscoveryResult result = Discover(g_mem, module.Map(), module);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (result.found) {
            log::Line("discovery: id Tech 5, complete in %lld ms (attempt %d)", static_cast<long long>(ms), attempt);
            g_discovery = std::move(result.found);
            break;
        }
        log::Line("discovery: stopped after %lld ms (id Tech 5): %s", static_cast<long long>(ms), result.why.c_str());
        if (std::chrono::steady_clock::now() - started > kStartupWait) throw std::runtime_error("id Tech 5 discovery failed");
        std::this_thread::sleep_for(kRetryEvery);
    }
    for (const std::string& line : Describe(*g_discovery, module.Map())) log::Line("%s", line.c_str());

    view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<view::Trackers>(config);
    if (gameProfile.worldSpaceYaw) view::PinWorldSpaceYaw(*gameProfile.worldSpaceYaw);
    view_hook::Install(*g_discovery, module.Map(), module, *g_trackers, std::move(gameProfile));
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, aiming);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::idt
