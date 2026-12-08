// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "discovery.h"
#include "game.h"
#include "hotkeys.h"
#include "listing.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "registrations.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

// The hook reads these for as long as the game runs.
std::unique_ptr<hpl3::Game> g_game;
std::unique_ptr<view::Trackers> g_trackers;

constexpr auto kStartupTimeout = std::chrono::seconds(180);

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    hpl3::Profile gameProfile = hpl3::Load(dir + L"\\profiles", exe);
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    const bool aiming = gameProfile.ads.has_value();

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const cameraunlock::memory::LoadedModule module(base);
    const cameraunlock::memory::ProcessMemory mem;
    log::Line("module: base 0x%llx, size 0x%llx, %zu code sections", static_cast<unsigned long long>(base),
              static_cast<unsigned long long>(module.Map().end - base), module.Map().code.size());
    const auto t0 = std::chrono::steady_clock::now();
    const std::optional<hpl3::ListingWriter> writer = hpl3::FindListingWriter(mem, module.Map(), module);
    if (!writer) throw std::runtime_error("HPL3 discovery found no call that writes the script API listing (hps_api.hps)");
    const hpl3::RegistrationScan scan = hpl3::ScanRegistrations(mem, module.Map(), module);
    std::size_t paired = 0;
    for (const auto& r : scan.all) paired += r.function != 0;
    log::Line("discovery: %zu script registrations in %zu functions, %zu with their native function", scan.all.size(),
              scan.functionsScanned, paired);

    const hpl3::LiveDiscovery live =
        hpl3::DiscoverFromListing(self, mem, module.Map(), module, *writer, scan, kStartupTimeout);
    log::Line("discovery: the game wrote its script API listing, %zu bytes, with 0x%llx", live.listingBytes,
              static_cast<unsigned long long>(writer->writer - base));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    for (const std::string& n : live.result.notes) log::Line("discovery: %s", n.c_str());
    log::Line("discovery: complete in %lld ms", static_cast<long long>(ms));

    g_game = std::make_unique<hpl3::Game>(*live.result.found);
    g_trackers = std::make_unique<view::Trackers>(config);
    hpl3::view::Install(*g_game, live.registry, base, g_trackers->Of(0), config, std::move(gameProfile));
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, aiming);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
