// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The game's own modules, and the refusals that keep the backend out of a
// game another mod is already in: each throws with what to remove before
// anything of this backend's is hooked.
namespace uht::duniarefusal {

// The executable and the DLLs beside it, each by its file name. The engine is
// in one DLL (FC64.dll in Far Cry 4, FC_m64.dll in Far Cry 5 and New Dawn,
// FC_m64d3d12.dll in Far Cry 6; the 32-bit Dunia.dll in Far Cry 2, FC3.dll or
// FC3_d3d11.dll in Far Cry 3 Blood Dragon) or in the executable
// (FCPrimal.exe).
std::vector<std::pair<std::wstring, HMODULE>> GameModules();

// Where another mod's hook on `function` in the engine module `map` leads: its
// DLL's path; none when the function is not hooked.
std::optional<std::string> HookedInto(const cameraunlock::memory::ModuleMap& map, std::uintptr_t function);

// Another mod already hooked `function` in the engine module `map`: two mods
// on one function fight over it. `what` names the function for the player.
void RefuseIfHooked(const cameraunlock::memory::ModuleMap& map, std::uintptr_t function, const char* what, const std::string& game);

// `at`, where a jump in front of a function ends, lies outside the engine
// module: another mod's hook on it.
void RefuseIfOutside(const cameraunlock::memory::ModuleMap& map, std::uintptr_t at, const char* what, const std::string& game);

// A CameraUnlock head-tracking mod loaded from the game's folder, under its
// own name or another (Far Cry 6's stands in for the game's
// tobii_gameintegration_x64.dll): it hooks the same camera functions. Headstart's
// own backends carry the mark too and are passed over by name; Headstart loads
// them from its own folder.
void RefuseIfAModIsLoaded(HMODULE self, const std::string& game);

}  // namespace uht::duniarefusal
