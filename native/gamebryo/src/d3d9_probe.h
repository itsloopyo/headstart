// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The device vtable is d3d9.dll's, shared by every device; a throwaway device
// on a hidden window hands it over.
namespace uht::gamebryo::view {

struct DeviceFunctions {
    void* present;
    void* reset;
};

// IDirect3DDevice9's Present and Reset. Throws when no probe device is made.
DeviceFunctions ProbeD3D9Device();

}  // namespace uht::gamebryo::view
