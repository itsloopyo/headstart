// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>
#include <psapi.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "engine_frame.h"
#include "paths.h"
#include "stereo/stereo_settings.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "game.h"
#include "hotkeys.h"
#include "profile.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;
namespace xp = exported::profile;

std::unique_ptr<view::Trackers> g_trackers;
std::unique_ptr<xp::Profile> g_profile;
std::unique_ptr<exported::Game> g_game;
std::unique_ptr<exported::Bound> g_bound;

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// The executable first, then every module loaded from the executable's
// folder: where an engine that exports its classes keeps them.
void AddModules(exported::Game& game, const std::wstring& exeDir, const std::wstring& exeName) {
    const HMODULE exe = GetModuleHandleW(nullptr);
    game.Add(uht::profile::Narrow(exeName), reinterpret_cast<std::uintptr_t>(exe));
    std::vector<HMODULE> modules(1024);
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed))
        throw std::runtime_error("the game's modules cannot be listed (error " + std::to_string(GetLastError()) + ")");
    modules.resize(std::min<std::size_t>(modules.size(), needed / sizeof(HMODULE)));
    const std::wstring dir = Lower(exeDir) + L"\\";
    for (const HMODULE m : modules) {
        if (m == exe) continue;
        const std::wstring path = cameraunlock::os::ModuleFilePath(m);
        const std::wstring lower = Lower(path);
        if (lower.compare(0, dir.size(), dir) != 0 || lower.find(L'\\', dir.size()) != std::wstring::npos) continue;
        game.Add(uht::profile::Narrow(path.substr(dir.size())), reinterpret_cast<std::uintptr_t>(m));
    }
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exeDir = exePath.substr(0, exePath.find_last_of(L"\\/"));
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    g_profile = std::make_unique<xp::Profile>(xp::Load(dir + L"\\profiles", exe));
    const xp::Profile& profile = *g_profile;
    log::Line("profile: %s (%s)", profile.source.c_str(), profile.name.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(profile));

    g_game = std::make_unique<exported::Game>();
    AddModules(*g_game, exeDir, exe);
    for (const auto& m : g_game->Names().Modules()) log::Line("module: %s, stamped 0x%08X", m.name.c_str(), m.timestamp);

    const cameraunlock::memory::ProcessMemory mem;
    g_bound = std::make_unique<exported::Bound>(exported::Bind(profile, *g_game, mem));
    for (const std::string& n : g_bound->notes) log::Line("bind: %s", n.c_str());

    g_trackers = std::make_unique<view::Trackers>(config);
#ifdef _WIN64
    std::optional<exported::EngineFrame> chromeFrame;
    if (Lower(exe) == L"dyinglightgame.exe") {
        try {
            chromeFrame = exported::FindEngineFrame(*g_game, mem);
        } catch (const exported::Undiscovered& e) {
            log::Line("3D: %s", e.what());
        }
    }
#endif
    exported::view::Install(*g_bound, profile, *g_trackers, config);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
#ifdef _WIN64
    if (chromeFrame) exported::StartEyes(*chromeFrame, stereo::SettingsFile(paths::ForModule(self)));
#endif
    hotkeys::Register(config, *g_trackers, profile.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
