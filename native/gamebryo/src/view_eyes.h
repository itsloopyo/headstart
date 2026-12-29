// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include <string>

// 3D, and the player inside the game with a VR headset on: the step of the game's main object that draws a frame is called
// once for each eye, with the world camera put where that eye is, and what the game draws after it is its HUD. The hook on
// that step is in only while the player has 3D or VR on. Everything is for the one thread that the game draws and presents on.
namespace uht::gamebryo::view::eyes {

// Hooks nothing yet. After live::Set, and with hooks initialised.
void Install(std::wstring settingsFile);

// Whether a VR headset has the picture, for which no head pose goes on the camera but by these eyes.
bool HeadsetUp();

// In Present, with the frame drawn and the pose still on: hands the eyes over, or packs them into the picture about to be
// shown. Answers whether the aim's reticle is not to be drawn on it any more.
bool Present(IDirect3DDevice9* device);

// Before the device is reset.
void LetGo();

}  // namespace uht::gamebryo::view::eyes
