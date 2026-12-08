// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "host_choice.h"

#include <stdexcept>

namespace uht::unity {

const wchar_t* HostFolder(bool bleedingEdge, bool coreModuleShipped, std::optional<bool> cameraHasOnPreCull) {
    if (bleedingEdge) return L"net472";
    if (coreModuleShipped) return L"net35";
    if (!cameraHasOnPreCull)
        throw std::runtime_error("the game's UnityEngine.dll has no UnityEngine.Camera, so which Unity this is cannot be told; "
                                 "no managed host is loaded");
    return *cameraHasOnPreCull ? L"net35" : L"legacy";
}

}  // namespace uht::unity
