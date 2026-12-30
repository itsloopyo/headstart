// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <cstddef>

// More than one part of a backend has to act before IDirect3DDevice9::Reset:
// whatever holds a resource in D3DPOOL_DEFAULT must let go of it, or the
// game's Reset fails. A Reset can carry one detour, so they share it here.
namespace uht::d3d9_reset {

using Before = void (*)(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params);

// IDirect3DDevice9::Reset's place in the device's method table.
inline constexpr std::size_t kResetSlot = 16;

// Hooks the Reset of `device`'s kind if it is not hooked yet, and adds
// `before` (once) to what runs ahead of every hooked Reset, on the thread that
// calls it, in the order added. A listener that holds resources of one device
// checks the device it is handed.
// At most four kinds of device and four listeners.
void Listen(IDirect3DDevice9* device, Before before);

// Hears what every hooked Reset came to. Answers true to have it done once more, with what `params` holds by then.
using After = bool (*)(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params, HRESULT result);
// There is one, for all devices.
void ListenAfter(After after);

}  // namespace uht::d3d9_reset
