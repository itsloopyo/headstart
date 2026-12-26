// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_marker_d3d9.h"

#include <Windows.h>

#define CAMERAUNLOCK_DX9_OVERLAY_IMPLEMENTATION
#include <cameraunlock/rendering/dx9_overlay.h>

namespace uht::view::d3d9 {

namespace cr = ::cameraunlock::rendering;

bool Install(void (*draw)(cr::OverlayDrawList&), cr::OverlayLogFn log) {
    cr::SetDX9OverlayLogger(log);
    auto* overlay = new cr::DX9Overlay();
    overlay->SetRenderCallback(cr::DX9DrawListCallback(draw));
    if (!overlay->Install()) return false;
    if (overlay->PresentHooked()) return true;
    log("only the CreateDevice hook went in, which draws nothing for a device made before it");
    return false;
}

IDirect3DDevice9* DrawingDevice() { return static_cast<IDirect3DDevice9*>(cr::DX9DrawingDevice()); }

void ReadFrames(void (*read)(void* device)) { cr::SetDX9BeforePresentCallback(read); }

}  // namespace uht::view::d3d9
