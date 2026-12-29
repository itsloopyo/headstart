// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>

#include <cameraunlock/rendering/overlay_draw_list.h>

struct IDirect3DDevice9;

// Core's Direct3D 9 overlay, behind an interface that keeps <d3d9.h> out of
// aim_marker_overlay.cpp.
namespace uht::view::d3d9 {

// Puts the overlay in with `draw` as its render callback. Leaked, as every hook
// is. False when Present itself was not hooked.
bool Install(void (*draw)(::cameraunlock::rendering::OverlayDrawList&), ::cameraunlock::rendering::OverlayLogFn log);

// The device whose frame `draw` is called over; null outside it.
IDirect3DDevice9* DrawingDevice();

// `read` is called in the overlay's Present after it has drawn. Nothing calls
// it when Install returned false.
void ReadFrames(void (*read)(void* device));

// Puts under the overlay's hooks what leaves out the frames the monitor would hold the game up for, while `on`. Once and
// for good; false while the overlay is not in.
bool PutPaceIn(const std::atomic<bool>& on);
// The same for a backend with its own hook on Present, which asks LeavesOut.
void PaceOwn(const std::atomic<bool>& on);
bool LeavesOut(IDirect3DDevice9* device);

}  // namespace uht::view::d3d9
