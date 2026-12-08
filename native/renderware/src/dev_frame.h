// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// Dev builds only (UHT_DEV_INPUT): the frame as presented, saved as
// CameraUnlockFrame.bmp beside the DLL whenever CameraUnlockFrame.request
// appears there. PrintWindow returns a white window for Bully.
namespace uht::rw::dev {

// Hooks IDirect3DDevice9::Present for the frame, starts the peek, and with
// CameraUnlockWindowed.txt beside the DLL makes every D3D9 device windowed.
void StartDevHooks(const std::wstring& dir);

}  // namespace uht::rw::dev
