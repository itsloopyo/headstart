// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

struct ID3D11DeviceContext;

// The game's Direct3D 11 frames. L.A. Noire also has a Direct3D 9 path (a
// graphics setting); there the head pose still applies, since it goes on the
// engine's camera, but nothing here fires, so the screen fit and the picture
// passes are not drawn.
namespace uht::bondi::d3d {

// Makes the game's D3D11 device creation wait from here until ReleaseDevices,
// so a swap chain the game has not made yet is made with the hooks in. The
// calling thread's own device calls do not wait. Throws when d3d11.dll's
// creation functions cannot be hooked.
void HoldDevices();
void ReleaseDevices();

// Hooks Present, and with `fit` the swap chain methods the screen fit needs,
// off a swap chain made for the purpose. Throws when one cannot be.
void Start(bool fit);

// Whether the game made a D3D11 device after HoldDevices: its swap chains are
// then new to the hooks. Any thread.
bool GameDeviceMadeSinceHooks();

// The game's immediate context, from the first frame it presents; null before.
ID3D11DeviceContext* GameContext();

}  // namespace uht::bondi::d3d
