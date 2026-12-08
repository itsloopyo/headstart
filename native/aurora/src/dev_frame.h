// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// Dev builds only (UHT_DEV_INPUT): the frame as presented, saved as
// CameraUnlockFrame.bmp beside the DLL whenever CameraUnlockFrame.request
// appears there. PrintWindow comes back black for The Witcher's window most of
// the time in a rig run.
namespace uht::aurora::dev {

// Hooks IDirect3DDevice9::Present, read off a device of our own on a hidden
// window: every device the process makes shares that table.
void StartFrameGrab(const std::wstring& dir);

}  // namespace uht::aurora::dev
