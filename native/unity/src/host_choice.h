// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

namespace uht::unity {

// Which managed host folder (host\<folder>\) a Mono game gets:
//   net472  MonoBleedingEdge (.NET 4.x class libraries);
//   net35   the legacy runtime with a UnityEngine whose Camera has onPreCull;
//   legacy  the legacy runtime with a Camera that has no onPreCull (Unity 4.3 has none).
// coreModuleShipped: the game's Managed folder holds UnityEngine.CoreModule.dll (Unity 2017.2 and
// later), where Camera has onPreCull. cameraHasOnPreCull: whether UnityEngine.dll's Camera has the
// field, or nullopt when UnityEngine.dll has no UnityEngine.Camera. With neither fact the Unity
// version cannot be told, and this throws rather than pick a host.
const wchar_t* HostFolder(bool bleedingEdge, bool coreModuleShipped, std::optional<bool> cameraHasOnPreCull);

}  // namespace uht::unity
