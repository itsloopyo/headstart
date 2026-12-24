// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "screen_cameras.h"

#include <iterator>

#include "stereo_layers.h"

namespace uht::unity {
namespace {

// A camera that draws the UI layer (5) alone.
constexpr int kUiLayerOnly = 1 << 5;

}  // namespace

void ScreenCameras::Collect(il::Object* ours) {
    all_.clear();
    depths_.clear();
    flat_.clear();
    std::vector<unity::Rect> views;
    for (il::Object* c : calls_.Cameras(hold_)) {
        if (c == ours || !calls_.ToScreen(c)) continue;
        const float depth = calls_.Depth(c);
        std::ptrdiff_t at = std::ssize(all_);
        while (at > 0 && depths_[static_cast<std::size_t>(at - 1)] > depth) --at;
        const bool flat = engine_.Orthographic(c) || calls_.CullingMask(c) == kUiLayerOnly;
        all_.insert(all_.begin() + at, c);
        depths_.insert(depths_.begin() + at, depth);
        flat_.insert(flat_.begin() + at, flat);
        if (!flat) views.push_back(calls_.Rect(c));
    }
    onePicture_ = unity::OnePicture(views);
}

void ScreenCameras::RaiseHud() {
    float over = 0;
    for (std::ptrdiff_t at; (at = HudUnderScene(depths_, flat_, over)) >= 0;) {
        il::Object* c = all_[static_cast<std::size_t>(at)];
        raised_.push_back({c, depths_[static_cast<std::size_t>(at)], over, GcHold(rt_.Api(), c)});
        calls_.SetDepth(c, over);
        all_.erase(all_.begin() + at);
        depths_.erase(depths_.begin() + at);
        flat_.erase(flat_.begin() + at);
        std::ptrdiff_t to = std::ssize(depths_);
        while (depths_[static_cast<std::size_t>(to - 1)] > over) --to;
        all_.insert(all_.begin() + to, c);
        depths_.insert(depths_.begin() + to, over);
        flat_.insert(flat_.begin() + to, true);
    }
}

void ScreenCameras::TakeOffHdr(il::Object* cam) {
    if (!calls_.Hdr(cam)) return;
    calls_.SetHdr(cam, false);
    hdr_.push_back({cam, GcHold(rt_.Api(), cam)});
}

void ScreenCameras::GiveBack() {
    for (const Raised& r : raised_)
        if (!rt_.Destroyed(r.cam) && calls_.Depth(r.cam) == r.over) calls_.SetDepth(r.cam, r.depth);
    raised_.clear();
    for (const Hdr& h : hdr_)
        if (!rt_.Destroyed(h.cam)) calls_.SetHdr(h.cam, true);
    hdr_.clear();
}

}  // namespace uht::unity
