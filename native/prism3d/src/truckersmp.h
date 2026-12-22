// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#ifdef _WIN32
#include <Windows.h>
#endif

// TruckersMP, the third-party multiplayer client, bans players for "any kind of tool to change
// gameplay" (its rule 2.1). Its launcher loads one of these modules before the game's own code
// runs, and the game loads its plugins in there too, so the plugin looks for itself, at the start
// and every frame. HeadStart keeps the same names (crates/headstart-core/src/engine.rs
// TRUCKERSMP_MODULES). They are Windows DLLs, which the games' own Linux version cannot load.
namespace uht::prism3d::truckersmp {

#ifdef _WIN32
inline constexpr const wchar_t* kModules[] = {L"core_ets2mp.dll", L"core_atsmp.dll"};

inline bool Loaded() {
    for (const wchar_t* m : kModules)
        if (GetModuleHandleW(m)) return true;
    return false;
}
#else
inline bool Loaded() { return false; }
#endif

}  // namespace uht::prism3d::truckersmp
