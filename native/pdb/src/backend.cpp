// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <chrono>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "profile.h"
#include "symbols.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<view::Trackers> g_trackers;

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exeDir = exePath.substr(0, exePath.find_last_of(L"\\/"));
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    const pdb::profile::Profile profile = pdb::profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", profile.source.c_str(), profile.name.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(profile));

    const std::wstring searchPath = pdb::SearchPath(exeDir, profile.pdbDirs);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);

    g_trackers = std::make_unique<view::Trackers>(config);
    {
        // Every name is bound once here; the PDB (tens of MB) is let go after.
        const auto t0 = std::chrono::steady_clock::now();
        const pdb::Symbols symbols(exePath, base, nt->OptionalHeader.SizeOfImage, searchPath);
        log::Line("symbols: %s, loaded in %lld ms", uht::profile::Narrow(symbols.PdbPath()).c_str(),
                  static_cast<long long>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
        pdb::view::Install(symbols, profile, *g_trackers, config);
    }
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, profile.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
