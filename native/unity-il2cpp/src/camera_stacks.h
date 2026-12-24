// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"

namespace uht::unity {

// URP's cameras that draw over another one's picture, with that one and never by themselves. The Mono host's
// Seams/CameraStacks.cs.
class CameraStacks {
public:
    // `who` is what the log's line starts with.
    CameraStacks(Runtime& rt, const Engine& engine, const StereoEngine& calls, const char* who);

    bool DrawnWithAnother(il::Object* cam) const;
    // Those stacked over `under` that draw, in their order.
    std::vector<il::Object*> Over(il::Object* under) const;
    // Before `under` is drawn with Camera.Render: gives those stacked over it their canvases. For a camera that is
    // not drawn after all they would still be there in the next frame, and be drawn twice.
    void EmitCanvases(il::Object* under) const;
    // Whether it runs post-processing.
    bool Post(il::Object* cam) const;
    // UniversalAdditionalCameraData, without which a camera has nothing stacked over it.
    il::Class* Data() const { return data_; }
    // Stacks `over` on a camera of ours, in place of what was there.
    void Stack(il::Object* ours, const std::vector<il::Object*>& over) const;

private:
    Runtime& rt_;
    const Engine& engine_;
    const StereoEngine& calls_;
    // UniversalAdditionalCameraData and its kind of a camera, null without a URP that stacks cameras.
    il::Class* data_ = nullptr;
    il::Field* kind_ = nullptr;
    // The cameras stacked over one.
    il::Field* stack_ = nullptr;
    il::Field* post_ = nullptr;
    il::Field* renderer_ = nullptr;
    // Gives a camera the canvases it shows, which Unity does itself for a frame's cameras and for the one that
    // Camera.Render draws, and not for those stacked over that one.
    StaticMember emit_;
};

}  // namespace uht::unity
