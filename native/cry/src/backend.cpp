// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/diagnostics/crash_handler.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "cry_discovery.h"
#include "cry_eyes.h"
#include "cry_game.h"
#include "cry_profile.h"
#include "profile_shared.h"
#include "cry_view_hook.h"
#ifdef UHT_DEV_INPUT
#include "cry_dev_shot.h"
#include "dev_input.h"
#endif
#include "feature_log.h"
#include "hotkeys.h"
#include <cameraunlock/memory/process_memory.h>
#include "trackers.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

// Injected while the game is still starting, the module holding the engine may
// not be loaded yet.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kRetryEvery = std::chrono::seconds(2);

const cameraunlock::memory::ProcessMemory g_mem;
std::unique_ptr<cameraunlock::memory::LoadedModule> g_module;
// A build that keeps the engine in its own DLLs: the framework's module
// (CryAction.dll, or the exe that links it in) and CryPhysics.dll.
std::unique_ptr<cameraunlock::memory::LoadedModule> g_framework;
std::unique_ptr<cameraunlock::memory::LoadedModule> g_physics;
std::unique_ptr<view::Trackers> g_trackers;

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring Directory(const std::wstring& path) { return path.substr(0, path.find_last_of(L"\\/") + 1); }

// The game's own modules: the executable and the DLLs beside it. The engine is
// in the executable or one of them (WHGame.dll in Kingdom Come, PreyDll.dll in
// Prey, CrySystem.dll in a build that keeps the engine in its own DLLs).
std::vector<std::pair<std::wstring, HMODULE>> GameModules() {
    const std::wstring exeDir = Lower(Directory(cameraunlock::os::ModuleFilePath(nullptr)));
    std::vector<HMODULE> handles(1024);
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
        throw std::runtime_error("EnumProcessModules failed (" + std::to_string(GetLastError()) + ")");
    handles.resize(needed / sizeof(HMODULE));
    std::vector<std::pair<std::wstring, HMODULE>> out;
    for (HMODULE h : handles) {
        const std::wstring path = cameraunlock::os::ModuleFilePath(h);
        if (Lower(Directory(path)) == exeDir) out.emplace_back(path.substr(path.find_last_of(L"\\/") + 1), h);
    }
    return out;
}

struct Found {
    std::wstring module;
    std::unique_ptr<cameraunlock::memory::LoadedModule> image;
    cry::Discovery discovery;
};

// Every game module that holds the engine's ISystem. More than one is a build
// discovery does not understand, and is refused rather than guessed at.
std::optional<Found> FindEngine(std::string& why) {
    std::vector<Found> found;
    why.clear();
    for (const auto& [name, handle] : GameModules()) {
        const std::string narrow = uht::profile::Narrow(name);
        std::unique_ptr<cameraunlock::memory::LoadedModule> image;
        try {
            image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
        } catch (const std::runtime_error& e) {
            why += narrow + ": " + e.what() + "; ";
            continue;
        }
        cry::Result r = cry::Discover(g_mem, image->Map(), *image);
        if (!r.found) {
            why += narrow + ": " + r.why + "; ";
            continue;
        }
        found.push_back({name, std::move(image), *r.found});
    }
    if (found.size() > 1) {
        std::string names;
        for (const Found& f : found) names += " " + uht::profile::Narrow(f.module);
        throw std::runtime_error("more than one module holds an ISystem:" + names);
    }
    if (found.empty()) return std::nullopt;
    return std::move(found.front());
}

// FindEngine, again every kRetryEvery until it finds the engine or
// kStartupWait has passed.
Found WaitForEngine() {
    const auto started = std::chrono::steady_clock::now();
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        std::string why;
        std::optional<Found> engine = FindEngine(why);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (engine) {
            log::Line("discovery: CryEngine in %s, complete in %lld ms (attempt %d)",
                      uht::profile::Narrow(engine->module).c_str(), static_cast<long long>(ms), attempt);
            return std::move(*engine);
        }
        log::Line("discovery: stopped after %lld ms: %s", static_cast<long long>(ms), why.c_str());
        if (std::chrono::steady_clock::now() - started > kStartupWait) throw std::runtime_error("CryEngine discovery failed");
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// A build that keeps the engine in its own DLLs (Crysis, Crysis Warhead) has
// CrySystem.dll hold the ISystem and every other module reach the system's
// environment through a gEnv pointer of its own. The framework and the values
// read through it are in the module that names the context establishment
// tasks: CryAction.dll in Crysis, Crysis64.exe in Warhead, which links
// CryAction and CryGame into the exe. gEnv->bMultiplayer is read where a
// module's IsMultiplayer script bind reads it, and the physical world where the
// modules' own ray queries find it. The modules are loaded with the system, so
// they are waited for as the engine is.
struct Split {
    std::wstring frameworkName;
    std::unique_ptr<cameraunlock::memory::LoadedModule> framework;
    std::unique_ptr<cameraunlock::memory::LoadedModule> physics;
};

// The one game module but the engine's that names the framework's tasks, or
// nothing while none is loaded.
std::unique_ptr<cameraunlock::memory::LoadedModule> FrameworkModule(std::wstring& name, std::string& why) {
    std::vector<std::pair<std::wstring, std::unique_ptr<cameraunlock::memory::LoadedModule>>> found;
    std::string unread;
    for (const auto& [file, handle] : GameModules()) {
        if (Lower(file) == L"crysystem.dll") continue;
        std::unique_ptr<cameraunlock::memory::LoadedModule> image;
        try {
            image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
        } catch (const std::runtime_error& e) {
            unread += "; " + uht::profile::Narrow(file) + " does not read (" + e.what() + ")";
            continue;
        }
        if (cry::NamesContextTasks(g_mem, image->Map())) found.emplace_back(file, std::move(image));
    }
    if (found.size() > 1)
        throw std::runtime_error("more than one module names the game framework's tasks: " + uht::profile::Narrow(found[0].first) +
                                 " and " + uht::profile::Narrow(found[1].first));
    if (found.empty()) {
        why = "no loaded module names the game framework's tasks (InitView.ClientActor, InitActionMap.ClientActor)" + unread;
        return nullptr;
    }
    name = found.front().first;
    return std::move(found.front().second);
}

std::unique_ptr<cameraunlock::memory::LoadedModule> Loaded(const std::wstring& name, std::string& why) {
    for (const auto& [file, handle] : GameModules())
        if (Lower(file) == Lower(name)) return std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
    why = uht::profile::Narrow(name) + " is not loaded";
    return nullptr;
}

Split WaitForSplit() {
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        std::string why;
        Split s;
        s.framework = FrameworkModule(s.frameworkName, why);
        if (s.framework) s.physics = Loaded(L"CryPhysics.dll", why);
        if (s.physics) return s;
        log::Line("discovery: waiting for the engine's own DLLs: %s", why.c_str());
        if (std::chrono::steady_clock::now() - started > kStartupWait) throw std::runtime_error("CryEngine discovery failed: " + why);
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// Each of gEnv->bMultiplayer and the physical world, where the engine's own
// module did not hold it.
void FindThroughEnv(cry::Discovery& d) {
    std::vector<std::pair<std::string, cry::EnvField>> flags;
    std::vector<std::pair<std::string, cry::PhysicalWorld>> worlds;
    std::string flagWhy, worldWhy;
    for (const auto& [name, handle] : GameModules()) {
        const std::string narrow = uht::profile::Narrow(name);
        std::unique_ptr<cameraunlock::memory::LoadedModule> image;
        try {
            image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
        } catch (const std::runtime_error& e) {
            flagWhy += narrow + ": " + e.what() + "; ";
            continue;
        }
        std::string why;
        if (cry::NamesMultiplayerBind(g_mem, image->Map())) {
            if (const auto flag = cry::MultiplayerThroughEnv(g_mem, image->Map(), why)) flags.push_back({narrow, *flag});
            else flagWhy += narrow + ": " + why + "; ";
        }
        if (cry::TagsRayQueries(g_mem, image->Map())) {
            if (const auto world = cry::PhysicalWorldThroughEnv(g_mem, image->Map(), why)) worlds.push_back({narrow, *world});
            else worldWhy += narrow + ": " + why + "; ";
        }
    }
    // Each module reaches the one environment through its own gEnv pointer:
    // the modules that read the flag must agree on where in it the flag is.
    if (!d.multiplayer) {
        bool agree = !flags.empty();
        for (const auto& [name, f] : flags) agree = agree && f.offset == flags.front().second.offset;
        if (agree) {
            d.multiplayerEnv = flags.front().second;
            log::Line("discovery: gEnv->bMultiplayer is +0x%x of %s's gEnv (%zu modules agree)", flags.front().second.offset,
                      flags.front().first.c_str(), flags.size());
        } else {
            d.multiplayerWhy = flags.empty() ? "no module's IsMultiplayer script bind reads it through gEnv"
                                             : "the modules' IsMultiplayer script binds read different bytes of gEnv";
            if (!flagWhy.empty()) d.multiplayerWhy += " (" + flagWhy + ")";
        }
    }
    if (d.physicalWorld) return;
    // Every module's own queries reach the same world through their own gEnv:
    // they must agree on where in it the world is, which slot is called and
    // the caller handed it.
    for (const auto& [name, w] : worlds)
        if (w.envOffset != worlds.front().second.envOffset || w.slot != worlds.front().second.slot ||
            w.caller != worlds.front().second.caller) {
            d.physicalWorldWhy = "the modules' ray queries disagree on the world's place, its slot or the caller (" +
                                 worlds.front().first + " against " + name + ")";
            return;
        }
    if (worlds.empty()) {
        d.physicalWorldWhy = "no module's ray queries reach the world through gEnv" + (worldWhy.empty() ? "" : " (" + worldWhy + ")");
        return;
    }
    d.physicalWorld = worlds.front().second;
    d.physicalWorldWhy.clear();
    log::Line("discovery: the physical world is +0x%x of %s's gEnv (%zu modules agree)", *worlds.front().second.envOffset,
              worlds.front().first.c_str(), worlds.size());
}

// Whether the profile reads the value `name` in a gate or [ads].
bool ProfileReads(const cry::profile::Profile& p, const std::string& name) {
    for (const auto& g : p.gates)
        for (const std::string& read : cry::profile::Reads(g))
            if (read == name) return true;
    return p.ads && std::find(p.ads->aiming.begin(), p.ads->aiming.end(), name) != p.ads->aiming.end();
}

// The code of every game module but the engine's and the framework's: the
// game's own DLL is not named, and the values' calls run into it whatever
// discovery found there (the actor's GetHealth is CryGame.dll's in Crysis).
std::vector<cameraunlock::memory::ModuleMap> GameCode(const cameraunlock::memory::LoadedModule& framework) {
    std::vector<cameraunlock::memory::ModuleMap> code;
    for (const auto& [name, handle] : GameModules()) {
        if (Lower(name) == L"crysystem.dll" || reinterpret_cast<std::uintptr_t>(handle) == framework.Map().base) continue;
        try {
            code.push_back(cameraunlock::memory::LoadedModule(reinterpret_cast<std::uintptr_t>(handle)).Map());
        } catch (const std::runtime_error& e) {
            log::Line("discovery: no value calls into %s, which does not read (%s)", uht::profile::Narrow(name).c_str(), e.what());
        }
    }
    return code;
}

// The weapon zoom node is in the game's own DLL, which is not named: every
// game module but the engine's and the framework's is looked through, and
// exactly one must hold it. Where the game is linked into the framework's
// module (Warhead), DiscoverFramework has already read it there.
void FindZoomedInGame(const cameraunlock::memory::LoadedModule& framework, cry::Game& game) {
    std::vector<std::pair<std::string, cry::value::Chain>> found;
    std::string unread, refused;
    for (const auto& [name, handle] : GameModules()) {
        if (Lower(name) == L"crysystem.dll" || reinterpret_cast<std::uintptr_t>(handle) == framework.Map().base) continue;
        const std::string narrow = uht::profile::Narrow(name);
        std::unique_ptr<cameraunlock::memory::LoadedModule> image;
        try {
            image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
        } catch (const std::runtime_error& e) {
            unread += " " + narrow + " (" + e.what() + ")";
            continue;
        }
        std::string why;
        if (auto chain = cry::FindWeaponZoom(g_mem, image->Map(), *image, framework.Map(), framework, *game.framework, why)) {
            found.push_back({narrow, *chain});
        } else if (why.rfind("0 RTTI type descriptors", 0) != 0) {
            refused += " " + narrow + " (" + why + ")";
        }
    }
    const std::string notRead = unread.empty() ? "" : "; not read:" + unread;
    if (found.size() != 1) {
        game.missing["weapon_zoomed"] = std::to_string(found.size()) + " of the game's modules hold a weapon zoom node read as one" +
                                        (refused.empty() ? "" : "; refused:" + refused) + notRead;
        return;
    }
    log::Line("discovery: weapon_zoomed is read through the weapon zoom node of %s%s", found.front().first.c_str(), notRead.c_str());
    game.values["weapon_zoomed"] = found.front().second;
    game.missing.erase("weapon_zoomed");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    const uht::profile::ExeFacts facts = uht::profile::RunningExe();
    const cry::profile::Profile gameProfile = cry::profile::Load(dir + L"\\profiles", exe, [&] { return facts; });
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    log::Line("profile: %s %s (product '%s')", gameProfile.source.c_str(), gameProfile.name.c_str(), facts.product.c_str());

    Found engine = WaitForEngine();
    const std::uintptr_t base = engine.image->Map().base;
    for (const std::string& line : cry::Describe(engine.discovery, base)) log::Line("%s", line.c_str());
    const auto gameStarted = std::chrono::steady_clock::now();
    cry::Game game = cry::DiscoverGame(g_mem, engine.image->Map(), *engine.image, engine.discovery, gameProfile);
    log::Line("discovery: the game's own code read in %lld ms",
              static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - gameStarted)
                                         .count()));
    for (const std::string& line : cry::Describe(game, base)) log::Line("%s", line.c_str());
    g_module = std::move(engine.image);
    cryview::Modules modules{g_module->Map(), g_module->Map(), g_module->Map()};
    if (Lower(engine.module) == L"crysystem.dll") {
        Split split = WaitForSplit();
        FindThroughEnv(engine.discovery);
        const cry::Game framework = cry::DiscoverFramework(g_mem, split.framework->Map(), *split.framework, gameProfile);
        for (const std::string& line : cry::Describe(framework, split.framework->Map().base))
            if (line.find("framework") != std::string::npos || line.rfind("value ", 0) == 0 || line.find("look") != std::string::npos)
                log::Line("%s: %s", uht::profile::Narrow(split.frameworkName).c_str(), line.c_str());
        game.framework = framework.framework;
        game.frameworkWhy = framework.frameworkWhy;
        game.lookIk = framework.lookIk;
        game.lookIkWhy = framework.lookIkWhy;
        game.values = framework.values;
        game.missing = framework.missing;
        if (game.framework && game.missing.count("weapon_zoomed") && ProfileReads(gameProfile, "weapon_zoomed"))
            FindZoomedInGame(*split.framework, game);
        modules.code = GameCode(*split.framework);
        g_framework = std::move(split.framework);
        g_physics = std::move(split.physics);
        modules.framework = g_framework->Map();
        modules.physics = g_physics->Map();
    }

    // After discovery, so the engine is in the module map; it chains to the engine's own filter.
    ::cameraunlock::diagnostics::InstallCrashHandler();
    g_trackers = std::make_unique<view::Trackers>(config);
    cryview::Install(engine.discovery, game, modules, g_trackers->Of(0), config, gameProfile);
    // Last, as it looks through all of the engine's code, and head tracking need not wait for that.
    if (gameProfile.stereoOff.empty()) {
        const std::vector<cry::Code> code = cry::ReadCode(g_mem, g_module->Map());
        cryeyes::Install({g_mem, g_module->Map(), *g_module, code}, engine.discovery, self);
    } else {
        log::Line("3D: the game stays flat: %s", gameProfile.stereoOff.c_str());
        feature::Off("stereo", gameProfile.stereoOff);
    }
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
    cry::dev::StartShots();
#endif
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
