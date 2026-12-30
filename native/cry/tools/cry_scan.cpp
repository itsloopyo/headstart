// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs CryEngine discovery against a game DLL on disk, with no game running:
//   cry_scan <path to WHGame.dll, PreyDll.dll, CrySystem.dll...> [profile.toml]
//   cry_scan <CrySystem.dll> <CryAction.dll or an exe> [profile.toml]
// A build that keeps the engine in its own DLLs keeps the game framework, and
// the values read through it, in CryAction.dll; the second form reads both.
// Crysis Warhead has no CryAction.dll and links the framework into
// Crysis64.exe, which the second form takes in its place.
// With a profile, what it asks for by name (HUD elements, value recipes, a
// light worn on the head, a Flash reticle, a tracked call) is looked for too.
// None of the DLL's code runs (map_image.h).

#include <Windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#include "cry_discovery.h"
#include "cry_eye_sites.h"
#include "cry_game.h"
#include "map_image.h"
#include <cameraunlock/memory/process_memory.h>

int wmain(int argc, wchar_t** argv) {
    const auto isDll = [](const wchar_t* a) {
        const std::wstring s(a);
        return s.size() > 4 && (_wcsicmp(s.c_str() + s.size() - 4, L".dll") == 0 || _wcsicmp(s.c_str() + s.size() - 4, L".exe") == 0);
    };
    const bool split = argc >= 3 && isDll(argv[2]);
    const int profileArg = split ? 3 : 2;
    if (argc < 2 || argc > profileArg + 1) {
        std::fprintf(stderr, "usage: cry_scan <game dll> [CryAction.dll or the exe] [profile.toml]\n");
        return 2;
    }
    try {
        uht::cry::profile::Profile profile;
        if (argc == profileArg + 1) {
            std::ifstream in(argv[profileArg]);
            if (!in) throw std::runtime_error("cannot open the profile");
            std::stringstream text;
            text << in.rdbuf();
            profile = uht::cry::profile::Parse(text.str(), "the profile");
        }
        // The framework's module first, while its base is free: an exe with no
        // relocations maps only there.
        const std::uintptr_t actionBase = split ? uht::cry::tools::MapImage(argv[2]) : 0;
        const std::uintptr_t base = uht::cry::tools::MapImage(argv[1]);
        const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
        const cameraunlock::memory::ProcessMemory mem;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        std::printf("fingerprint: timestamp 0x%08lx, image size 0x%08lx\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
        const uht::cry::Result r = uht::cry::Discover(mem, module.Map(), module);
        if (!r.found) {
            std::printf("not found: %s\n", r.why.c_str());
            return 1;
        }
        for (const std::string& line : uht::cry::Describe(*r.found, base)) std::printf("%s\n", line.c_str());
        const uht::cry::Game game = uht::cry::DiscoverGame(mem, module.Map(), module, *r.found, profile);
        for (const std::string& line : uht::cry::Describe(game, base)) std::printf("%s\n", line.c_str());
        try {
            const std::vector<uht::cry::Code> code = uht::cry::ReadCode(mem, module.Map());
            for (const std::string& line : uht::cry::eye_sites::Describe(uht::cry::eye_sites::Find({mem, module.Map(), module, code}), base)) std::printf("%s\n", line.c_str());
            const uht::cry::eye_sites::MovieSites movies = uht::cry::eye_sites::FindMovies({mem, module.Map(), module, code});
            std::printf("two eyes: a movie is drawn at RVA 0x%llx and begins at RVA 0x%llx\n", static_cast<unsigned long long>(movies.draw - base), static_cast<unsigned long long>(movies.begin - base));
        } catch (const std::runtime_error& e) {
            std::printf("two eyes: %s\n", e.what());
        }
        if (split) {
            const cameraunlock::memory::LoadedModule action(actionBase, cameraunlock::memory::Pages::Copied);
            std::printf("-- the game framework's module\n");
            const uht::cry::Game values = uht::cry::DiscoverFramework(mem, action.Map(), action, profile);
            for (const std::string& line : uht::cry::Describe(values, actionBase)) std::printf("%s\n", line.c_str());
            // What the other modules beside it reach through their gEnv.
            const std::filesystem::path dir = std::filesystem::path(argv[1]).parent_path();
            // The framework's exe is read too, as the backend reads every game
            // module, from the copy already mapped: an exe with no relocations
            // maps only at its own base.
            for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                const bool frameworkFile = std::filesystem::equivalent(entry.path(), argv[2]);
                if (_wcsicmp(entry.path().extension().c_str(), L".dll") != 0 && !frameworkFile) continue;
                std::uintptr_t otherBase = actionBase;
                if (!frameworkFile) try {
                        otherBase = uht::cry::tools::MapImage(entry.path().wstring());
                    } catch (const std::exception& e) {
                        std::printf("-- %ls: not read (%s)\n", entry.path().filename().c_str(), e.what());
                        continue;
                    }
                const cameraunlock::memory::LoadedModule other(otherBase, cameraunlock::memory::Pages::Copied);
                std::string mpWhy, worldWhy;
                const bool named = uht::cry::NamesMultiplayerBind(mem, other.Map());
                const bool tagged = uht::cry::TagsRayQueries(mem, other.Map());
                const auto mp = named ? uht::cry::MultiplayerThroughEnv(mem, other.Map(), mpWhy) : std::nullopt;
                const auto world = tagged ? uht::cry::PhysicalWorldThroughEnv(mem, other.Map(), worldWhy) : std::nullopt;
                if (named && !mp) std::printf("-- %ls: no multiplayer flag (%s)\n", entry.path().filename().c_str(), mpWhy.c_str());
                if (mp) std::printf("-- %ls: gEnv at RVA 0x%llx, bMultiplayer +0x%x\n", entry.path().filename().c_str(),
                                    static_cast<unsigned long long>(mp->global - otherBase), mp->offset);
                if (world)
                    std::printf("-- %ls: gEnv at RVA 0x%llx, pPhysicalWorld +0x%x, RayWorldIntersection +0x%x, caller %d\n",
                                entry.path().filename().c_str(), static_cast<unsigned long long>(world->global - otherBase),
                                *world->envOffset, world->slot, world->caller);
                else if (tagged)
                    std::printf("-- %ls: no physical world (%s)\n", entry.path().filename().c_str(), worldWhy.c_str());
                // The zoom node in a game DLL of its own (Crysis CryGame.dll).
                if (values.framework) {
                    std::string zoomWhy;
                    if (const auto zoomed =
                            uht::cry::FindWeaponZoom(mem, other.Map(), other, action.Map(), action, *values.framework, zoomWhy))
                        std::printf("-- %ls: value weapon_zoomed: %s\n", entry.path().filename().c_str(),
                                    uht::cry::value::Text(*zoomed).c_str());
                    else if (zoomWhy.rfind("0 RTTI type descriptors", 0) != 0)
                        std::printf("-- %ls: no weapon_zoomed (%s)\n", entry.path().filename().c_str(), zoomWhy.c_str());
                }
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
