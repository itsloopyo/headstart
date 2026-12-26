// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <string>

namespace uht::dev {

// Development builds only. A test makes `folder`/CameraUnlockFrame.request, and the frame about to be shown is saved
// beside it as CameraUnlockFrame.bmp. A capture of a Direct3D 9 window can come out white.
void SaveFrameIfAsked(IDirect3DDevice9* device, const std::wstring& folder);

}  // namespace uht::dev
