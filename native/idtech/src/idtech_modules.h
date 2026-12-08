// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <string>
#include <utility>
#include <vector>

// The game's modules, for what is found in one that loads after the backend
// (BRINK's gamex86.dll declares the cvars its gates read and holds sdUI).
namespace uht::idtech {

// The modules loaded from the game's own folder, by handle and file name.
std::vector<std::pair<HMODULE, std::wstring>> GameModules();

// How many passes a module is read in before it is passed over: enough for
// one listed while it was still loading to have run its static constructors.
inline constexpr int kScansPerModule = 5;
// How long a search of the modules waits between passes.
inline constexpr DWORD kModuleRetryMs = 2000;

}  // namespace uht::idtech
