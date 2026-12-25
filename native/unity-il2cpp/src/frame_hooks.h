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
    // A scriptable pipeline has rendered `cameras` (a List<Camera>, or a Camera[] before Unity 2021.1),
    // which is every camera of the frame or a round of its own. Raised only when asked for.
    virtual void EndFrame(il::Object* cameras) = 0;
    // The engine has waited by the game's frame rate limit, and no script has run in this frame. Raised only when asked for.
    virtual void FrameBegan() = 0;
    // Every script's LateUpdate has run this frame. Raised only when asked for.
    virtual void LateUpdated() = 0;
    // The whole frame is drawn, canvases too, and not yet shown. Raised only when asked for.
    virtual void FrameDrawn() = 0;

protected:
    ~FrameListener() = default;
};

// Hooks the frame tick and returns once the game has come to one. Until then the engine is still starting, though its
// assemblies are loaded, and a call into it from here can bring the game down. Call once, before InstallFrameHooks.
void WaitForFirstFrame(Runtime& rt);

// Hooks the rest of the game's frame for `listener`, which must outlive the game: the hooks are
// never taken off. `scriptablePipeline` chooses the camera events; `endOfFrame` asks
// for EndFrame as well. Call once.
void InstallFrameHooks(Runtime& rt, const Engine& engine, bool scriptablePipeline, bool endOfFrame, FrameListener& listener);

// Throws when this game's build has no way to what the two below ask for. Neither is asked for by it.
void RequireFrameEnds(Runtime& rt, bool scriptablePipeline);

// Asks for EndFrame on a scriptable pipeline whose hooks are in, if InstallFrameHooks was not asked. Throws
// when this Unity does not say.
void WatchPipelineEnd(Runtime& rt);

// Asks for LateUpdated and FrameDrawn, by two systems of ours in the game's player loop; RequireFrameEnds comes first.
// Again it puts back what the game has set a loop without, and answers whether it had to. Throws when one cannot be put
// there. A change to the loop holds from the next frame. Game thread only.
bool WatchLoop(Runtime& rt);

// Asks for FrameBegan, by one more, which WatchLoop puts back from then on with the two. The same goes for it.
void WatchFrameBegin(Runtime& rt);

}  // namespace uht::unity
