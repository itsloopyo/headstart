// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string_view>

#include "aim_marker_overlay.h"

namespace uht::unity {

// The overlay for what a game draws with, by the name Unity gives it (SystemInfo.graphicsDeviceType).
inline view::Renderer RendererNamed(std::string_view graphicsDeviceType) {
    if (graphicsDeviceType == "Direct3D9") return view::Renderer::D3D9;
    if (graphicsDeviceType == "Direct3D11") return view::Renderer::D3D11;
    if (graphicsDeviceType == "Direct3D12") return view::Renderer::D3D12;
    return view::Renderer::Other;
}

}  // namespace uht::unity
