// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <windows.h>

#include <cstdio>

#include <cameraunlock/logging/file_log.h>

#include "pose_applier.h"

// CryNetwork loads PunkBuster's client or server for a multiplayer game (Far
// Cry's and Crysis's Pb\pbcl.dll, pbsv.dll, pbag.dll); once one is in the
// process, the pose stays off for the rest of the run, whatever the gates say.
// Called once a frame; it looks every 60th.
namespace uht::cry {

inline void WatchPunkBuster(unsigned long long frame) {
    if (frame % 60 != 1 || uht::view::StoppedForAntiCheat()) return;
    for (const wchar_t* name : {L"pbcl.dll", L"pbsv.dll", L"pbag.dll", L"pbcls.dll", L"pbags.dll"})
        if (GetModuleHandleW(name)) {
            char narrow[32];
            std::snprintf(narrow, sizeof narrow, "%ls", name);
            uht::view::StopForAntiCheat();
            ::cameraunlock::logging::Line("anticheat: PunkBuster's %s is loaded; head tracking is off for the rest of this run",
                                          narrow);
            return;
        }
}

}  // namespace uht::cry
