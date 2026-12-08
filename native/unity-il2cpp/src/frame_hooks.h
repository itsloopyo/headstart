// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "runtime.h"
#include "unity_engine.h"

// Where the backend is called from the game's frame: the frame tick
// (Canvas.SendWillRenderCanvases, after LateUpdate and before anything renders)
// and each camera's render, through the scriptable pipeline's events or the
// built-in pipeline's Camera.FireOnPreCull and FireOnPostRender.
namespace uht::unity {

class FrameListener {
public:
    // Once a frame, after the game's LateUpdate and before anything renders.
    virtual void Tick() = 0;
    virtual void PreRender(il::Object* cam) = 0;
    virtual void PostRender(il::Object* cam) = 0;
    // Every camera has rendered. Raised only on a scriptable pipeline, and only when asked for.
    virtual void EndFrame() = 0;

protected:
    ~FrameListener() = default;
};

// Hooks the game's frame for `listener`, which must outlive the game: the hooks are
// never taken off. `scriptablePipeline` chooses the camera events; `endOfFrame` asks
// for EndFrame as well. Call once.
void InstallFrameHooks(Runtime& rt, const Engine& engine, bool scriptablePipeline, bool endOfFrame, FrameListener& listener);

}  // namespace uht::unity
