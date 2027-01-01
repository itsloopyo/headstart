// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <chrono>
#include <mutex>

#include "headstart_vr.h"
#include "stereo/gl_bridge.h"
#include "stereo/stereo_pointer.h"
#include "stereo/stereo_settings.h"
#include "stereo/stereo_window.h"

namespace uht::java {

class Display {
public:
    int Begin(const stereo::Settings& settings, std::uint64_t frame, HeadStartVrFrame& out);
    int Show(const HeadStartVrPictures& pictures);
    void End();

private:
    std::mutex lock_;
    stereo::Settings settings_;
    HeadStartVrFrame last_{};
    unsigned width_ = 0, height_ = 0;
    std::chrono::steady_clock::time_point next_{};
    std::chrono::nanoseconds period_{};
    HGLRC context_ = nullptr;
    unsigned program_ = 0, pointerTexture_ = 0;
    stereo::PointerLayer pointer_;
    unsigned wideTexture_ = 0, wideTarget_ = 0;
    unsigned wideWidth_ = 0, wideHeight_ = 0;
    std::unique_ptr<stereo::BridgeGl> bridge_;
    stereo::WideWindow window_{[](IDXGISwapChain* chain) { return chain->Present(0, 0); }};
};

}  // namespace uht::java
