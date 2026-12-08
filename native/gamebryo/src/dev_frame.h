// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <string>

// Dev builds only (UHT_DEV_INPUT): the frame as presented, the reticle
// included, saved as CameraUnlockFrame.bmp beside the DLL whenever
// CameraUnlockFrame.request appears there. PrintWindow returns a black frame
// for this renderer, and the game's own screenshot is taken before the
// reticle is drawn (fallout-new-vegas-headtracking src/isolated_input.cpp).
namespace uht::gamebryo::dev {

void SetFrameFolder(const std::wstring& dir);
void SavePresentedFrameIfAsked(IDirect3DDevice9* device);

}  // namespace uht::gamebryo::dev
