// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <string>

namespace uht::gamebryo::dev {

// Development builds only. A test makes `folder`/CameraUnlockTrace.request, and the next frame's targets, clears, copies,
// views and counts of draws are written beside it as CameraUnlockTrace.txt. Called as each frame has been shown.
void TraceFrameIfAsked(IDirect3DDevice9* device, const std::wstring& folder);

}  // namespace uht::gamebryo::dev
