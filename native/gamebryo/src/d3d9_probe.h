// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "d3d9_reset.h"

// The device vtable is d3d9.dll's, shared by every device; a throwaway device
// on a hidden window hands it over.
namespace uht::gamebryo::view {

// IDirect3DDevice9's Present, with `beforeReset` put ahead of its Reset. Throws
// when no probe device is made. MinHook must be initialised.
void* ProbeD3D9Device(d3d9_reset::Before beforeReset);

}  // namespace uht::gamebryo::view
